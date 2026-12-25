#pragma once
#include "graphics_global.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>
#include <vine/windowing/NativeWindowHandle.hpp>

#include "Capabilities.hpp"
#include "Diagnostics.hpp"
#include "ImageRef.hpp"
#include "Readback.hpp"
#include "RenderDiagnostic.hpp"
#include "RenderPass.hpp"
#include "ShaderProgram.hpp"
#include "WindowPresentTarget.hpp"

VN_GRAPHICS_NS_BEGIN

class RenderFrameExecutor;
class RenderTarget;
class Material;
class MaterialInstance;

/**
 * @brief Why a surface target was or was not handed out (see RenderDevice::createSurfaceTarget).
 *
 * @details
 * - The three ways a window can be refused are three different situations with three different answers for the host:
 *   a device that never presents (plan no window at all), a surface this device cannot serve (the window belongs to
 *   this device but not to this surface: a cross-GPU drag, a kind it does not decode - the host either keeps drawing
 *   off-screen or brings up a device that can), and a window already occupied (the host asked for a second target on
 *   a window that has one - one live swapchain per window is a platform constraint, see WindowPresentTarget).
 * - The machine answer is a code the host switches on, and the sentence travels on the diagnostics channel; "this
 *   device presents nothing" is answered SILENTLY, because a display-less device is a first-class
 *   state rather than a failure (see Capabilities::presentation).
 * - This is the CODE inside SurfaceTargetResult: the created target is the product that answer carries, so it is not
 *   a value a caller can read without the status that classifies it (see ReadbackStatus for the same split).
 */
enum class SurfaceTargetStatus : std::uint8_t
{
    Ok,                 // The target was created.
    NoPresentation,     // This device presents nothing at all: it has no window half (never an error - see
                        // Capabilities::presentation).
    UnsupportedSurface, // This device has a window half but cannot serve THIS surface (a kind it does not
                        // decode, or a window it does not own).
    WindowOccupied,     // The window already has a live target: one window carries one live swapchain,
                        // so the second ask is refused.
};

/**
 * @brief The answer of createSurfaceTarget: the window target it handed out, with the status that classifies it.
 *
 * @details
 * - ONE VALUE, status and product together (the ReadbackResult shape): the device pairs #SurfaceTargetStatus::Ok
 *   with the target and every refusal with a null target, so a refusal carries no target and the reason travels with
 *   the value. The fields are public value members; use `ok()` before reading the target, and pair them the same way
 *   when building a value by hand.
 * - EVERY ANSWER STATES ITS CLASSIFICATION: construction takes both, and there is no default constructor - a
 *   default-constructed answer would have to claim something the device never answered.
 * - The target is BORROWED, and the device that made it owns it: it lives until that device is DESTROYED or the area
 *   is unbound (see RenderDevice::createSurfaceTarget and RenderArea::bindTarget). A window closing DETACHES the
 *   target rather than dangling the handle.
 *
 * @note
 * - The sentence for the two refusals that are not "this device presents nothing" travels on the diagnostics channel
 *   once per episode (see RenderDevice::createSurfaceTarget); @ref status is the machine-readable half a host
 *   switches on.
 */
struct VN_GRAPHICS_API SurfaceTargetResult {
    /**
     * @brief Answers @p status with @p target - the construction form, naming both together.
     *
     * @param status What the ask answered (see SurfaceTargetStatus).
     * @param target The window target, or null on every answer but #SurfaceTargetStatus::Ok.
     */
    SurfaceTargetResult(SurfaceTargetStatus status, rptr<WindowPresentTarget> target) noexcept
      : status(status)
      , target(target)
    {}

    /// The classification: #SurfaceTargetStatus::Ok when @ref target is non-null on device answers.
    SurfaceTargetStatus status;
    /// The borrowed window target (see the struct's own note); null on device answers other than #SurfaceTargetStatus::Ok.
    rptr<WindowPresentTarget> target;

    /**
     * @brief Gets whether the device handed out a target.
     *
     * @return true when @ref status is #SurfaceTargetStatus::Ok.
     */
    bool ok() const noexcept
    {
        return status == SurfaceTargetStatus::Ok;
    }

    /**
     * @brief Answers the call directly, for a caller that tests the value.
     *
     * @return true when @ref status is #SurfaceTargetStatus::Ok.
     */
    explicit operator bool() const noexcept
    {
        return ok();
    }
};

/**
 * @brief How a device reaches the display: the CREATION input a host states once (see RenderDevice::capabilities).
 *
 * @details
 * - The three answers differ in what the host must have BEFORE the device exists:
 *   - None: nothing. The device presents nothing at all - it runs the frames that name no target (the off-screen
 *     form, see RenderFrameExecutor::executeFrame), and createSurfaceTarget answers NoPresentation silently,
 *     because a display-less device is a first-class state (a bake, a CI run, a compute node), not a failure.
 *   - Probe: nothing either, and the device brings up a window of its own when the host never asks for one. It is
 *     the default, and what a host that lets the device own its surface relies on. The window comes from
 *     `windowing::createWindow()` (`windowing-design.md` 2.6): the backend creates no window of its own, and the
 *     device pumps the one it owns at each presenting frame's start. A window belongs to a thread (a Win32 message
 *     queue, an X11 display), so a Probe device's frames are driven on the thread that brought it up.
 *   - Handle: the host's window handle (DeviceDesc::native_handle). The window is part of the creation input rather
 *     than a later createSurfaceTarget() call, which is the shape a UI host with a surface already has.
 * - `capabilities().presentation` is answered FROM this value, so a host reads back what it asked for instead of
 *   inferring it from whether a target happened to be handed out.
 */
enum class DevicePresentation : std::uint8_t
{
    None,   // The device presents nothing: `capabilities().presentation == false`, and createSurfaceTarget
            // answers NoPresentation without a report.
    Probe,  // The device presents; with no window asked for it brings up one of its own (the default).
    Handle, // The device presents; the host's window is the creation input (see DeviceDesc::native_handle).
};

/** @brief What a device is created with: how it reaches the display, and the window that is part of what it IS. */
struct VN_GRAPHICS_API DeviceDesc {
    DevicePresentation presentation{ DevicePresentation::Probe }; // How this device reaches the display.
    /// The host's window when @ref presentation is Handle, tagged with the API that may interpret it (an `HWND`, an
    /// X11 `Window` and an xcb window are not interchangeable); ignored otherwise. A Handle without a valid handle is
    /// a wiring error, and the device reports it when it is brought up.
    vn::windowing::NativeWindowHandle native_handle{};

    /**
     * @brief Where this device may keep state that OUTLIVES the session (a pipeline cache, a shader cache), or empty.
     *
     * @details
     * - THE LOCATION IS THE HOST'S DECISION. What is worth persisting is the backend's business; WHERE a user's files
     *   go is not - an application has an organization, an application name and a data directory, and a render backend
     *   has none of those. So a host that wants warm starts states a directory and a host that states none gets a
     *   device that keeps nothing.
     * - EMPTY MEANS "ASK THE BACKEND'S OWN DEFAULT": a backend loaded by an application as a plugin uses its plugin
     *   data directory (`appfw::PluginLoadContext::ensureDataDirectory`), and a backend with no application behind it
     *   (a tool, a test, a bake) keeps nothing. A stated directory always wins over that default.
     * - WHAT MAY APPEAR HERE IS THE BACKEND'S: one file per cache, keyed by the device and driver that produced it, so a
     *   directory shared between machines or driver versions is safe to state (a foreign cache is refused, not
     *   trusted). Nothing here is required for correctness - a missing or unreadable directory costs a cold start.
     */
    vn::String cache_directory{};
};

/**
 * @brief The DEVICE half of a backend: what one GPU has, what it remembers, and the windows it can hand out.
 *
 * @details
 * - WHY A CONTRACT OF ITS OWN. A device is the longest-lived thing in the stack: windows come and go on top of it
 *   (WindowPresentTarget), frames are run by it or for it (RenderFrameExecutor), and one host may present through
 *   several windows while keeping ONE copy of what it uploaded and compiled. That is what this face answers: what the
 *   GPU can do (capabilities), what it retains for the host (targets, passes, content programs, transfers), and where
 *   its reports go (diagnostics). It is also the SWAPCHAIN FACTORY - a target is created by the device that will
 *   present through it, so a host never has to build a swapchain to get a device (see createSurfaceTarget, and Q1/Q2
 *   of the axis that shaped this: a device is not initialized with a window, but "will anything be shown" is part of
 *   what it is).
 * - WHAT A DEVICE IS TOLD, and when - each is a RESOURCE announcement, not a frame call:
 *   - how it presents (DeviceDesc): the CREATION input, stated by whoever created it - and the one that decides
 *     whether the device has a window half at all (DevicePresentation::None is a device created without a window);
 *   - setRenderTarget(target): a target the host will draw into or read back, so the device can hold it and build its
 *     attachments before any frame names it (null selects the default framebuffer, which needs none);
 *   - releasePass / releaseRenderTarget: the pass / target is going away - forget what was keyed by it (see each
 *     entry);
 *   - setDefaultContentProgram: the program content with no program of its own is drawn with - a property of the
 *     FRAME half, so it is announced to the executor or session that draws (RenderFrameExecutor::setDefaultContentProgram),
 *     and a device that runs its own frames forwards it there;
 *   - setDiagnosticsRoute / setDiagnosticSink: where this device's reports go.
 * - WHAT A DEVICE IS ASKED, and what each answer is:
 *   - capabilities(): what it can do, as ONE value (Capabilities) - asked before a frame is driven, because a
 *     capability decides how it is driven;
 *   - createSurfaceTarget(): the window half, one target per window (WindowPresentTarget), as ONE answer carrying
 *     the target or the status that refused it (see SurfaceTargetResult);
 *   - readColorImage / readDepthImage: a target's pixels (or depths), or the machine-readable reason there are none
 *     (see ReadbackResult - `Unsupported` is the expected answer for "this device cannot", which is what a host gates
 *     the feature on);
 *   - diagnosticCount() / diagnosticCount(category): what it had to say, counted on its OWN route; every engine
 *     that borrows this device installs its route too (setDiagnosticsRoute), so each engine's count and sink see
 *     the device's reports as well, and the device keeps its own count for callers driving it directly.
 * - WHO DRIVES THE LIFECYCLE. The party that CREATED the device owns initialize()/shutdown(); an engine takes a
 *   SHARED REFERENCE to it (RenderEngine::setDevice) but never brings it up or takes it down. That is what makes one
 *   device serve several engines: two engines driving one device would otherwise tear each other's session down,
 *   and the second engine's initialize() would destroy the first one's - both silently. A device an engine drives
 *   is up by definition, so an engine whose device is not up reports it instead of driving frames into nothing.
 * - THREADING. ONE FRAME AT A TIME PER EXECUTOR, CHECKED. An executor call from a second thread WAITS for that
 *   executor's frame in flight and a re-entrant call is REFUSED - the backend enforces it and reports the refusal
 *   rather than waiting for itself. SEVERAL EXECUTORS MAY RUN AT THE SAME TIME: a backend
 *   that hands out drivers through `createFrameDriver()` may run their frame bodies concurrently, which is what
 *   makes two engines cost two frames' worth of host time rather than two assets' worth. What a backend must state is
 *   which of its verbs may overlap: frame bodies may overlap each other, a frame that presents is serialised with
 *   every other frame, and the HOST VERBS (`setRenderTarget`, `createSurfaceTarget`, the readbacks, ...) wait for the
 *   frames in flight - they are the DEVICE'S promise, not an impossible host duty. Two verbs are deliberately outside
 *   that rule because they answer a different question: `releaseRenderTarget` and `releaseContent` remove what they
 *   name and PARK it against the device's completion clock instead of waiting (`R6`), which is why their contract is
 *   "no frame still NAMES it" rather than "no frame is running". A device that runs frames concurrently must still
 *   serialise ITS OWN reports - it calls the sink from one thread at a time - but that is the device's half only: the
 *   engine's route is shared with the host (`Diagnostics.hpp`), so a sink may still be entered by two threads at once
 *   (a frame reporting while the host reports its own finding) and has to tolerate it. A device must not assume its
 *   state stays on the same thread across an initialize()/shutdown() pair. THE ENTRY POINT ABOVE THIS ONE HAS THE SAME
 *   RULE FROM THE OTHER SIDE: a second host thread driving one engine's `frame()` is REFUSED
 *   (`EngineNotReadyReason::Concurrent`) instead of queued behind the frame in flight, because two frames are a queue
 *   and not a pipeline (`graphics-threading.md` 2.17). The
 *   diagnostic sink is invoked synchronously from inside a device call, so a sink must record and return, never call
 *   back into the device (a re-entrant frame is refused, not queued, and a readback asked from inside a frame answers
 *   `ReadbackStatus::Failed` instead of waiting for the frame it is itself inside).
 * - FAILURE. A device reports what it could not do instead of degrading silently (see setDiagnosticSink) and never
 *   throws across this interface: initialize() returns false, the readback verbs answer a `ReadbackResult`, and
 *   createSurfaceTarget() answers a `SurfaceTargetResult` whose status names the refusal with no target; a request
 *   that cannot be served leaves the previous state intact. A false return never means "partially applied". A false initialize() must not leave a half-built
 *   session behind: the creator calls shutdown() only after a successful initialize(), so the device owns the
 *   cleanup of its own partial state.
 * - GROWING THIS INTERFACE. A backend is compiled as its own module, so a verb added here is a change to a foreign
 *   vtable: it ships with a DEFAULT implementation ("not answering keeps the default") and
 *   `VN_RENDER_BACKEND_ABI_VERSION` (`BackendAbi.hpp`) is bumped in the same change, which turns a module that was not
 *   rebuilt into one diagnostic (`engine.backend.abi_mismatch`) instead of a call into the wrong slot.
 *   The default exists so that the recompile a bump demands costs no edit; it never means an old binary keeps working.
 *   WHEN A DEFAULT IS LEGAL, the absence of an answer has to be a TRUE statement about this device: it hands out no
 *   window (createSurfaceTarget answers `NoPresentation` with no target), it keeps no per-target or per-driver GPU state
 *   (releaseRenderTarget / releasePass / releaseFrameDriver have nothing to reclaim), or it cannot read back
 *   (`Unsupported`). A verb whose omission would LEAK a resource or answer the wrong fact stays pure. Nothing else can
 *   see a forgotten override, which is why a new backend checks its override list against this sentence.
 * - RenderBackend is the aggregate a device that also executes frames and presents through one window implements
 *   today (see its own note); a device is reference-counted through that aggregate, which is what a factory returns.
 */
class VN_GRAPHICS_API RenderDevice {
  public:
    virtual ~RenderDevice() = default;

    /** @brief Brings the device up: queues, caches, pipelines - and the windows it was asked to serve.
     *
     * @details
     * - THREAD [HOST SERIALIZED]: the device creator calls it; for a Probe device it creates the window on this call's thread, which must also drive every
     *   presenting frame. Serialize with shutdown, engine detach and frames.
     * - THE CREATOR CALLS IT, not the engine (see the class note): the host that made the device is the only party
     *   that knows when it is no longer needed, and an engine that drove this would take a shared device down under
     *   whoever else is still drawing through it.
     * - A `Probe` DEVICE'S WINDOW IS BORN HERE when the host asked for nothing: `windowing::createWindow()` runs on
     *   this call's thread, which is therefore the thread every presenting frame of that device must run on - a window
     *   belongs to the thread that owns its message queue / display connection (see DevicePresentation).
     * - Called after the host asked for what it wants presented (createSurfaceTarget - the window is a CREATION
     *   input on Vulkan, see the axis' Q1) and announced the frame-side settings a session bakes as it starts
     *   (RenderFrameExecutor::setDefaultContentProgram).
     * - Called again on a live device, it FOLLOWS WHAT WAS ANNOUNCED: a re-announced window is moved onto, a device
     *   whose session is unchanged keeps it (nothing is torn down, nothing is recompiled).
     *
     * @return true when the device is ready to render; false when a required resource could not be created. On false
     *         the device owns the cleanup of whatever it built (its creator does not call shutdown() after a failed
     *         initialize()) and reports the reason on its diagnostics channel.
     */
    virtual bool initialize() = 0;

    /** @brief Releases everything the device owns for the current session.
     *
     * @details
     * - THREAD [HOST SERIALIZED]: the device creator calls it; serialize with initialize and all engine users, and do not tear the device down while a
     *   borrowed engine or frame still names it.
     * - Safe to call after a failed initialize(), before any initialize(), or twice: when it returns, the device must
     *   be in the state of a freshly constructed one and initializable again.
     * - Every window / GPU object the session created must be gone. Its CREATOR calls it - when the device is being
     *   destroyed or when the host wants the session rebuilt; an engine detaches without it (see
     *   RenderEngine::shutdown).
     */
    virtual void shutdown() = 0;

    /** @brief Gets whether the device is up (see @ref initialize).
     *
     * @details
     * - THREAD [HOST SERIALIZED]: lifecycle read; changes only on the creator's serialized initialize/shutdown calls and is read by an engine during its
     *   interval attach.
     * - The question an engine asks before it attaches: a borrowed device that is not up would take its frames and
     *   draw them nowhere, so this is what turns that into one report instead of a silently empty picture.
     * - A device that has never come up, one whose initialize() failed, and one that was shut down all answer false.
     *
     * @return true when the device is ready to render.
     */
    virtual bool initialized() const noexcept = 0;

    /** @brief Gets the frame half of this device: how one frame comes out (see RenderFrameExecutor).
     *
     * @details
     * - A device that runs its own frames answers itself; one that separates the two hands out the object that does.
     * - The answer is a property of the device, not a state: it does not change over a session, and the reference
     *   stays valid for as long as the device lives.
     *
     * @return The frame executor of this device.
     */
    virtual RenderFrameExecutor& executor() = 0;

    /**
     * @brief Borrows a frame executor from this device: the object a host drives frames through.
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: a device host verb gated by the backend: another host thread waits for frames in flight, and a frame-body reentry is
     *   refused/reported rather than waiting for itself; an engine calls it from its lifecycle interval.
     * - ONE DEVICE, ONE OR MORE DRIVERS. The default answers executor() - the device's own driver - so every backend
     *   that has not split its frame machinery keeps the exact shape it had, and a host that drives one engine sees no
     *   difference. A backend that hands out more than one (see `.ai/design/graphics-sessions.md`) answers a NEW
     *   executor per call; each is a frame driver with its own waiting and its own per-frame state, and which of them
     *   may run concurrently is that backend's documented contract.
     * - OWNERSHIP: THE DEVICE OWNS WHAT IT HANDS OUT. The reference is valid until releaseFrameDriver() or the device's
     *   shutdown(); the caller never destroys it.
     * - A backend that needs its device up to build a driver documents that and answers null until it is.
     *
     * @return The borrowed executor, or null when the device cannot hand one out (not initialized, or exhausted).
     */
    virtual rptr<RenderFrameExecutor> createFrameDriver()
    {
        return &executor();
    }

    /**
     * @brief Returns an executor a host borrowed through @ref createFrameDriver.
     *
     * @details
     * - THREAD [HOST SERIALIZED]: call only when no frame is driving that executor any more; the device may destroy the driver's objects at once. An engine
     *   returns it during its serialized lifecycle teardown.
     * - The default does nothing: a device whose createFrameDriver() answers its own executor has nothing to reclaim.
     * - Releasing the device's OWN executor is a no-op, so a host that releases what it borrowed can do so
     *   unconditionally.
     * - Call it only when nothing is driving that executor any more; the device may destroy the driver's objects at
     *   once.
     *
     * @param session The executor to return (ignored when it is not one this device handed out).
     */
    virtual void releaseFrameDriver(RenderFrameExecutor& session)
    {
        (void)session;
    }

    /** @brief Creates a target this device presents a window through (see WindowPresentTarget).
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: gated device host verb: another host thread waits for frames in flight, a frame-body reentry is refused/reported by the
     *   backend gate, and an engine calls it from its serialized attach.
     * - THE WINDOW HALF, created where the swapchain will live: one live target per window, because a window carries
     *   one live swapchain (a platform constraint, not a choice - see WindowPresentTarget).
     * - The handle is a CREATION input rather than a later announcement, which is what a device needs before it comes
     *   up: a Vulkan device is built with the surface it will present to (see the axis' Q1), so a host names the
     *   window here and the target is what a recreated window is later re-announced on
     *   (WindowPresentTarget::setWindowHandle).
     * - THE HANDLE IS TAGGED (`windowing::NativeWindowHandle`): it states which platform API may interpret it, so a
     *   backend refuses an API it does not serve instead of handing the wrong library a pointer that looks like a
     *   window (`windowing-design.md` 2.7 / 6.4).
     * - A device that presents nothing answers `NoPresentation` with no target and NO report: a display-less device
     *   is a first-class state rather than a failure. The other two refusals are reported once per episode on the
     *   diagnostics channel, because a host that asked for a window it cannot have has to hear it.
     *
     * @param native_handle The window to present through, tagged with its platform API. An INVALID handle names no
     *                      window: a `Probe` device then brings up one of its own, and any other device refuses it (a
     *                      `Handle` device has no window to fall back on, and a `None` device answers NoPresentation
     *                      before looking).
     * @return The answer: @ref SurfaceTargetResult::status says whether a target was handed out and
     *         @ref SurfaceTargetResult::target is the borrowed target, non-null exactly on #SurfaceTargetStatus::Ok.
     *         The target is BORROWED, and the device that made it owns it: it lives until that device is DESTROYED or
     *         the area is unbound (see RenderArea::bindTarget - RenderEngine::shutdown unbinds it, and the device's
     *         creator is the one that releases the device). A window closing is the device's own business: it
     *         DETACHES the target (the handle is gone, and a resize or a present afterwards is a no-op that answers
     *         the truth), it does not hand the area a dangling object.
     */
    [[nodiscard]] virtual SurfaceTargetResult createSurfaceTarget(vn::windowing::NativeWindowHandle native_handle)
    {
        (void)native_handle;
        return SurfaceTargetResult(SurfaceTargetStatus::NoPresentation, nullptr);
    }

    /** @brief Sets a render target the host will use.
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: gated device host verb: another host thread waits for frames in flight and a frame-body reentry is refused rather than
     *   waiting for itself; call it between frames.
     * - The host's announcement of a target it is about to draw into or read back - a RESOURCE announcement, not a
     *   frame call: which pass draws into which target travels inside the frame value (see PassDraw::target),
     *   and this is how a host configures a target BEFORE any frame names it. The device BUILDS the target's GPU
     *   attachments from the announcement (a shape it cannot build is reported once and the announcement is not
     *   taken), so the first frame that names it builds nothing.
     * - nullptr selects the default framebuffer, which needs no announcement: a frame that names no target draws into
     *   it.
     *
     * @param target Render target the host will use, or nullptr for the default framebuffer.
     */
    virtual void setRenderTarget(rptr<RenderTarget> target) = 0;

    /** @brief Forgets every piece of state the device keyed by this pass' identity.
     *
     * @details
     * - THREAD [HOST SERIALIZED]: called by the engine after the pass table removes the row; the caller guarantees no frame in flight will name the pass
     *   again, and an async backend parks its retained state.
     * - WHAT THIS IS: the host (through RenderEngine::removePassesOwnedBy, or a whole-session applyPlan) says "this
     *   pass will not exist again", so a backend may drop whatever it retained UNDER THAT IDENTITY. A backend that retains nothing by pass
     *   identity has nothing to forget; one that keys a slot by it forgets that slot.
     * - WHAT THIS IS NOT: it does not free a target. A pass owns no target - what a pass draws into is either the
     *   host's (released by releaseRenderTarget) or the frame's transient (owned by the engine's resource table),
     *   and RenderEngine::removePassesOwnedBy releases the explicit one in the same place. Nor does any backend keep a
     *   compiled pipeline per pass identity (pipelines are keyed by their own description), so "free the pass'
     *   GPU objects" is not a statement a backend can keep.
     * - It is separate from releaseRenderTarget() because the two identities are separate: a target may outlive
     *   the pass that drew into it, and a pass may draw into the window.
     * - The default no-op lets a device that keeps no per-pass state ignore the call; that is the honest answer,
     *   not a missing implementation.
     *
     * @param pass The pass being removed (borrowed for the call; the RenderPass object stays the caller's).
     */
    virtual void releasePass(rptr<const RenderPass> pass)
    {
        (void)pass;
    }

    /** @brief Releases device GPU resources for a removed render target.
     *
     * @details
     * - THREAD [HOST SERIALIZED]: the caller guarantees no frame in flight still names the target; a backend that submits inside its frame frees now, an
     *   async backend parks the free. Called during engine table changes or teardown.
     * - Called by the engine before a target's owning pass/slot is dropped: the device frees the attachments it built
     *   for that target (and the sampling slots that referenced it).
     * - The RenderTarget object stays a logical description owned by the caller, and the device must not keep a
     *   pointer to it.
     *
     * @warning
     * - BETWEEN FRAMES: the caller guarantees that no frame in flight still names @p target. A device that submits and
     *   waits inside its frame can free immediately because of that guarantee - the guarantee is the contract, not the
     *   device's timing - and a device that retires asynchronously (see
     *   `../decisions/ADR-2026-11-15-device-is-a-pool-sessions-own-frames.md`) parks the free until every session is
     *   past it. Calling this while another thread drives a frame that names the target is the host's error, and the
     *   device cannot see it.
     *
     * @note
     * - The default no-op answers for a device that BUILDS no per-target state (it keeps the target as the host's
     *   description and allocates nothing for it); a device that creates attachments OVERRIDES this, because what it
     *   forgot would live until shutdown() and nothing else would report it.
     *
     * @param target The target being removed (borrowed for the call).
     */
    virtual void releaseRenderTarget(rptr<RenderTarget> target)
    {
        (void)target;
    }

    /** @brief Releases the device's GPU residency of a content object the host still owns.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: the tables a release names are locked and the release is parked without waiting for frames; callable while another thread
     *   records, and reports run through borrowed routes.
     * - Recognized content: Geometry, ShaderProgram and Texture - and, through the overloads below, the stream
     *   buffers a geometry reads. Materials are not Objects: their values are packed into each draw's uniform
     *   buffer and they keep no per-material GPU state, so they use the typed Material / MaterialInstance
     *   overloads below. Any other Object is not content and is refused, not silently ignored.
     * - The object stays valid and keeps its revision; the next frame that names it uploads, compiles or
     *   builds its tables again. This releases a COPY, not the host's object.
     * - The release is SCHEDULED, not synchronous: rows and compiled objects are parked through the session's
     *   retirement queue, so a command buffer that already names them is past before they leave. Textures leave
     *   the image cache immediately; retained descriptor sets keep their own shares.
     * - A release that lands while another thread records is the case this shape exists for (see the THREAD bullet
     *   above); it is not a between-frames verb - the same sentence `RenderEngine::releaseContent` states, because
     *   the two layers are one contract.
     * - WHAT IT NAMES IS THE VALUE THE OBJECT HAS CACHED, never one built to find out (graphics-content-lifecycle.md
     *   2.4): a revision nobody has described has nothing resident, and a SUPERSEDED revision ends at the frame end that
     *   finds its value ended. The default returns false (a device that keeps no content residency has nothing to
     *   release).
     *
     * @param content Content object to evict; null is refused.
     * @return true when @p content was recognized and the release was accepted (scheduled, or nothing was
     *         resident); false when it is not content, the device is not up, or the release cannot be parked
     *         safely (the session has not learned its in-flight count).
     */
    virtual bool releaseContent(rptr<const Object> content)
    {
        (void)content;
        return false;
    }

    /**
     * @brief Releases the GPU residency of a material asset.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: same any-thread locked/parked release contract as the Object overload.
     * - A material keeps no per-material GPU state: its values are packed into each draw's uniform buffer, so a
     *   release is recognized and accepted as a no-op.
     *
     * @param material The material asset.
     * @return true when the device recognizes material content and is up; false on the default (a device that
     *         keeps no content residency has nothing to release).
     */
    virtual bool releaseContent(const Material& material)
    {
        (void)material;
        return false;
    }

    /**
     * @brief Releases the GPU residency of a material instance.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: same any-thread locked/parked release contract as the Object overload.
     * - A material keeps no per-material GPU state: its values are packed into each draw's uniform buffer, so a
     *   release is recognized and accepted as a no-op.
     *
     * @param instance The material instance.
     * @return true when the device recognizes material content and is up; false on the default (a device that
     *         keeps no content residency has nothing to release).
     */
    virtual bool releaseContent(const MaterialInstance& instance)
    {
        (void)instance;
        return false;
    }

    /** @brief Releases the GPU residency of a vertex-or-instance stream read from @p buffer.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: the bytes are named by address and the release is locked/parked without waiting for frames; callable while another thread
     *   records.
     * - WHY A BUFFER IS ITS OWN ENTRY AND NOT AN `Object`: a `Buffer` is content DATA, not a scene object (see
     *   graphics-content-lifecycle.md 2.6) - it has no identity a plan names, and the residency is keyed by its
     *   ADDRESS plus its revision. An overload names exactly the thing that is released without pretending a buffer
     *   is a node, and without widening the Object entry into an unchecked pointer.
     * - WHY BY REFERENCE: a buffer that does not exist has no residency to release, so "absent" is not a case this
     *   verb takes - which also keeps `releaseContent(nullptr)` meaning the Object entry (a literal null is never
     *   ambiguous against a reference parameter).
     * - The geometry that reads it is NOT affected: its rows and tables stay (it is still live content), and the next
     *   frame that draws it uploads the stream again - which is what this release costs. To drop the residency of
     *   every stream a geometry reads, release the Geometry.
     * - A buffer no stream was uploaded from is already released (true).
     * - The release names bytes by their address, so the thread that announced them is irrelevant (see the object
     *   overload's THREAD bullet).
     *
     * @param buffer Stream buffer (a geometry's vertex channel or its instance transforms).
     * @return true when the buffer was recognized and the release was accepted (scheduled, or nothing was
     *         resident); false when the device is not up or the release cannot be parked safely.
     */
    virtual bool releaseContent(const vn::Buffer<float>& buffer)
    {
        (void)buffer;
        return false;
    }

    /** @brief Releases the GPU residency of the index stream read from @p buffer (see the float overload above).
     *
     * @param buffer Index buffer (a geometry's primitive indices).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: the bytes are named by address and the release is locked/parked without waiting for frames; callable while another thread
     *   records.
     *
     * @return true when the buffer was recognized and the release was accepted (see the float overload).
     */
    virtual bool releaseContent(const vn::Buffer<std::uint32_t>& buffer)
    {
        (void)buffer;
        return false;
    }

    /** @brief Reads back one colour image of an off-screen target, blocking until the copy has completed.
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: blocks until frames in flight and the copy complete; another host thread waits at the device gate, while a call from
     *   inside a frame is answered InsideFrame/Failed instead of self-waiting.
     * - @p image names the target AND which image of it, exactly as a declared pass input does (see ImageRef):
     *   `Kind::Color` with an attachment index (the depth counterpart is readDepthImage). Reading pixels changes
     *   nothing about the target, and the image may be borrowed/const - a host reading a target it did not create can
     *   still ask for its pixels.
     * - BLOCKING, AND COUNTED: the verb waits for the frames in flight, submits one copy on the device's own staging
     *   machinery and waits for it, so the answer is this call's picture rather than a later frame's. Every completed
     *   read is one device stop in the device's record (`FrameReport`'s retention numbers); a refusal decided from the
     *   target's record stops nothing.
     * - ONE QUESTION, ONE ANSWER: the packed texels and the classification travel together in the returned
     *   `ColorReadback`, so a refusal returns an EMPTY picture instead of leaving an out-parameter a caller might read
     *   as this frame's pixels (see ReadbackResult; the out-parameter shapes are deleted, `G4`).
     * - THE BYTES ARE THE STORED TEXELS, NO CONVERSION: tightly packed, width * height *
     *   `colorBytesPerTexel(format)` bytes, row-major, row 0 at the top. The channels are R, G, B, A in that order (the
     *   first one or two of them for `R8` / `RG8`) and hold the numbers the colour attachment already contains - no
     *   channel swap, no linear/sRGB conversion, no tone mapping. A `ColorFormat::R8` target is a `*_UNORM` image, so
     *   the values are what the shading stage wrote, one byte per channel.
     * - A FLOAT COLOUR FORMAT IS `Unsupported`, permanently: which formats a device can pack is a fact about the
     *   format, not about this frame (see `colorBytesPerTexel`), and the readable family is the 8-bit one - a float
     *   attachment is refused rather than handed back as bytes that would misread every texel.
     * - The default implementation reports the operation as unsupported; a device that implements readback overrides it
     *   (staging buffer, image-to-buffer copy, queue/fence synchronisation).
     * - The classification is `ReadbackStatus`, and WHICH ANSWER WINS is the precedence its own note states - a
     *   request that can never be served answers permanently first, a not-yet-built target answers `NotReady` before the
     *   request is judged. The device also reports its own failures on its diagnostics channel (see the class
     *   contract).
     * - THE ANSWER OWNS ITS BUFFER: a verb that filled a caller's vector would have to decide whether a refusal
     *   leaves it alone, and a caller cannot tell a stale picture from this frame's. A caller that wants to keep the
     *   allocation keeps `values` and moves it back in; no `readInto(span)` door is opened while nothing demands one
     *   (`G8`).
     *
     * @param image Image to read: a bound `Kind::Color` image whose attachment is in [0, target->colorCount())
     *              (borrowed, and const - reading changes nothing about it).
     * @return The answer: `Ok` and the packed texels (see the width rule above), or the classification that says why
     *         there are none.
     */
    [[nodiscard]] virtual ColorReadback readColorImage(const ImageRef& image)
    {
        (void)image;
        return ColorReadback{ ReadbackStatus::Unsupported, {} };
    }

    /** @brief Reads back the depth image of an off-screen target, blocking until the copy has completed.
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: same blocking device-gate contract as readColorImage: waits for frames in flight and the copy, and a frame-body call
     *   answers a refusal instead of self-waiting.
     * - Synchronously reads the target's depth buffer as width * height floats in [0, 1], row-major, answering with
     *   them in `DepthReadback::values`. @p image must be a bound `Kind::Depth` image; anything else is `Invalid`.
     * - Ownership, blocking, support and answer model match readColorImage(): one value carrying picture and
     *   classification, and the default implementation reports the operation as unsupported.
     * - A target whose depth is BORROWED (`RenderTarget::shareDepth`) answers `Invalid`: the image belongs to the lender,
     *   so the request names an image this target does not have - read it through the source target instead.
     *
     * @param image Image to read: a bound `Kind::Depth` image (borrowed, and const like readColorImage's).
     * @return The answer: `Ok` and one normalised depth per texel, or the classification that says why there are none.
     */
    [[nodiscard]] virtual DepthReadback readDepthImage(const ImageRef& image)
    {
        (void)image;
        return DepthReadback{ ReadbackStatus::Unsupported, {} };
    }

    /** @brief Reads attachment @p attachment of @p target: the short spelling of the image verb above.
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: forwards to the virtual image readback with the same blocking device-gate contract.
     * - It builds the `Kind::Color` image for (@p target, @p attachment) and calls the virtual above, so the two
     *   spellings cannot diverge: "attachment N of that target" is a convenience over "this declared image", not a
     *   second readback path (`G1`, `G4`).
     * - A null @p target builds an unbound image, which the backend answers as `Invalid` - the answer the previous
     *   `(target, index)` spelling gave, because a caller with no target has nothing to read either way.
     *
     * @param target     Off-screen target whose colour attachment to read (an empty hande answers Invalid).
     * @param attachment Colour attachment index in [0, target->colorCount()); 0 is the attachment a pass with one
     *                   colour output writes.
     * @return The answer (see readColorImage(const ImageRef&)).
     */
    [[nodiscard]] ColorReadback readColorImage(const sptr<RenderTarget>& target, int attachment = 0)
    {
        return readColorImage(*makeReadbackImage(target, attachment, ImageRef::Kind::Color));
    }

    /** @brief Reads the depth attachment of @p target: the short spelling of the image verb above.
     *
     * @param target Off-screen target whose depth buffer to read (an empty handle answers Invalid).
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: forwards to the virtual image readback with the same blocking device-gate contract.
     *
     * @return The answer (see readDepthImage(const ImageRef&)).
     */
    [[nodiscard]] DepthReadback readDepthImage(const sptr<RenderTarget>& target)
    {
        return readDepthImage(*makeReadbackImage(target, 0, ImageRef::Kind::Depth));
    }

    /** @brief Gets what this device can do (see Capabilities).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: returns the device's fixed capability description as a value; safe to query while frames run.
     * - The engine asks this where a capability decides how a frame is driven - before a pass staged through a target
     *   is handed over, and once per frame, because a capability that changes under a running session would mean the
     *   host planned the last frame against a stale description (see RenderEngine::frame).
     * - A device that can do nothing extra says so by the DEFAULT (every field false, see Capabilities); a device
     *   that can do something overrides this and answers its own description.
     *
     * @return The capabilities of this device, whole.
     */
    virtual Capabilities capabilities() const noexcept
    {
        return {};
    }

    /** @brief Installs a route every diagnostic this device reports goes through.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: synchronized with reports through the device's shared route snapshot; an in-flight report keeps its route state alive, and
     *   removal never races a report.
     * - The engine owns its own route (see Diagnostics.hpp) and hands it to the device it drives, so the engine's
     *   own reports and this device's reports are counted and forwarded in the same place: a host that asks the
     *   engine "did anything unexpected happen" gets one answer, not half of one.
     * - A device may be BORROWED by several engines (they do not own its lifecycle, see the class note), and each of
     *   them keeps its own route. Every report therefore goes to EVERY route installed here - so a second engine
     *   never takes the first one's count away - and the accessors below answer from the device's own route, which
     *   also receives all of them.
     * - A device driven without an engine (a test, a tool) is never handed one and answers every accessor below from
     *   the private route it was born with - so such a user sees no change at all.
     *
     * - INSTALLING AND REMOVING ARE SYNCHRONIZED WITH REPORTS: the device keeps a shared snapshot of the route
     *   states, so a report already in flight on another engine's thread holds its state alive and finishes even
     *   when this route is removed or its engine is destroyed.
     *
     * @param route Route to report through; the device shares the route's state until it is removed with
     *              @ref removeDiagnosticsRoute.
     */
    virtual void setDiagnosticsRoute(Diagnostics& route);

    /** @brief Stops reporting into a route a previous @ref setDiagnosticsRoute installed.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: synchronized with reports through the device's shared route snapshot; an in-flight report keeps its route state alive
     *   until it returns and no later report sees the removed route.
     * - Called by the engine that installed the route when it stops driving this device. A report already in flight
     *   keeps the route's shared state alive until it returns; no later report sees the removed route.
     * - Removing a route nobody installed changes nothing; the device's own route is never removed.
     *
     * @param route Route to stop reporting into.
     */
    virtual void removeDiagnosticsRoute(Diagnostics& route);

    /** @brief Installs the sink that receives device diagnostics.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: replaces the device's own route sink under that route's lock; concurrent report sinks must serialize their own state.
     * - A device reports what it could not serve (a rejected geometry, a dropped channel, a shader that fell back to
     *   the built-in one, an off-screen target it could not build) instead of degrading silently, so a host can
     *   surface it — log, overlay, telemetry — without the device having to link a logging framework or write to
     *   stderr.
     * - Installing no sink keeps the device's own stderr tracing and still counts every diagnostic
     *   (diagnosticCount()).
     * - The sink is invoked synchronously from inside the device call that reported, so it must only record and
     *   return — calling back into the device from a sink is unsupported.
     * - The sink belongs to THIS device's OWN route: an engine that borrows the device installs its own route and
     *   its own sink (RenderEngine::setDiagnosticSink), and this call does not replace it. Reports go to the
     *   device's own route and to every borrowed engine route, so a sink set here only hears reports made on the
     *   device while no engine sink claims the answer (see diagnosticSink()).
     *
     * @param sink Callback invoked for every diagnostic on this device's own route, or empty to clear.
     */
    virtual void setDiagnosticSink(DiagnosticSink sink);

    /** @brief Gets a COPY of the sink reports currently reach (empty when none).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: copies the active route sink so a concurrent replacement cannot race the read.
     * - A borrowed engine route's non-empty sink is preferred (the first such route in installation order); when no
     *   borrowed route has one, this device's own sink answers.
     * - A copy: the route may have its sink replaced from another thread while this reads it, so a reference into
     *   its storage would be a handle on something a report is writing (see Diagnostics).
     *
     * @return The active sink, or an empty callback when none is installed.
     */
    DiagnosticSink diagnosticSink() const;

    /** @brief Gets how many diagnostics were reported through this device's OWN route.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic count read from the device's own route.
     * - Counted whether or not a sink is installed, so a host can gate on "did anything unexpected happen" without
     *   listening. The device's own route receives every report this device (and the sessions it builds) makes, so
     *   this is the device-side total; each borrowed engine's route keeps its own total too (RenderEngine::diagnosticCount).
     * - THE SCOPE IS THE ORIGINS DEFINED BY DiagnosticOrigin: a host's injected report is not one of the device's
     *   findings.
     *
     * @return Total number of diagnostics reported through this device's own route.
     */
    std::size_t diagnosticCount() const;

    /** @brief Gets how many diagnostics of @p category were reported through this device's own route.
     *
     * @param category Category to count.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic per-category count read from the device's own route.
     *
     * @return Number of reported diagnostics in that category on this device's own route.
     */
    std::size_t diagnosticCount(DiagnosticCategory category) const;

  protected:
    /**
     * @brief Gets the route this device reports through (its own).
     *
     * @details
     * - For a device that builds sub-objects which report on their own (a session, an executor): they must be handed
     *   this route rather than a second one, or their reports would be counted elsewhere and their sentences would
     *   never reach the host's sink. Every borrowed engine route also receives what this route reports (see
     *   setDiagnosticsRoute).
     *
     * @return This device's own diagnostic route.
     */
    Diagnostics& diagnosticsRoute() noexcept
    {
        return owned_route_;
    }

    /**
     * @brief Reports one diagnostic to every installed route and counts it (see RenderDiagnostic).
     *
     * @details
     * - THE FORM THAT CARRIES A CODE: severity, category, the stable `code`, the `subject` and (when it applies) the
     *   `limit`, so a host can act on the report without parsing the sentence.
     * - Devices call this instead of failing silently. The device keeps its own out-of-band tracing (e.g. stderr) in
     *   addition to the sink, so an unmodified host sees today's behaviour plus a programmatic channel.
     *
     * @param diagnostic What to report.
     */
    void reportDiagnostic(const RenderDiagnostic& diagnostic);

    /**
     * @brief Reports a diagnostic whose cause is fully described by its category (no finer code).
     *
     * @details
     * - THE MIGRATION FORM: `check_diagnostic_formats.py` refuses new call sites of this shape, and the ones already
     *   written are ratcheted by a baseline. A site that can name its cause uses the coded overload above.
     *
     * @param severity How bad the situation is.
     * @param category What it is about.
     * @param message  Human-readable detail, with the numbers involved.
     */
    void reportDiagnostic(DiagnosticSeverity severity, DiagnosticCategory category, const String& message);

    /**
     * @brief Builds the image the short readback spelling names (target + attachment + kind).
     *
     * @details
     * - A DERIVATION, NOT A MIGRATION SHIM: the short overloads (see readColorImage / readDepthImage) name an image for
     *   the length of the call, so the object exists only inside it and the two spellings cannot diverge - "attachment
     *   N of that target" is a convenience over "this declared image", and the one implementation is the virtual verb.
     * - An empty target stays UNBOUND, which the backend answers as Invalid - the same answer the spelling with an
     *   explicit ImageRef gives for an image nothing bound.
     *
     * @param target     Target to name (an empty handle builds an unbound image).
     * @param attachment Attachment index inside @p target.
     * @param kind       Which image of the target this is.
     * @return The image, bound when @p target is not empty.
     */
    [[nodiscard]] static sptr<ImageRef> makeReadbackImage(const sptr<RenderTarget>& target, int attachment, ImageRef::Kind kind);

    RenderDevice() = default;

  private:
    /// The route used when no engine handed one over (see setDiagnosticsRoute).
    Diagnostics owned_route_;
    /// The shared states of the routes the engines that borrowed this device installed (see setDiagnosticsRoute),
    /// each of which receives every report. Immutable snapshot replaced under routes_mutex_; a report copies the
    /// shared pointer under the lock and invokes the states after releasing it, so a callback may re-enter the
    /// device and a concurrent removal cannot invalidate a call already in flight.
    using BorrowedRoutes = std::vector<std::shared_ptr<detail::DiagnosticsState>>;
    mutable std::mutex                       routes_mutex_;
    std::shared_ptr<const BorrowedRoutes>    borrowed_routes_{ std::make_shared<const BorrowedRoutes>() };
};

VN_GRAPHICS_NS_END
