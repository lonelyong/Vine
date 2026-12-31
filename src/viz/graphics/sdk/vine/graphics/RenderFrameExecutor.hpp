#pragma once
#include "graphics_global.hpp"

#include <vine/Ptr.hpp>

#include "FrameDescription.hpp"
#include "FrameReport.hpp"
#include "PrepareReport.hpp"
#include "PresentTarget.hpp"
#include "ShaderProgram.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief The frame half of a device: how ONE frame comes out (see RenderDevice::executor).
 *
 * @details
 * - WHY IT IS ITS OWN CONTRACT. A device says what a GPU has (queues, resources, capabilities) and how a window is
 *   presented (RenderDevice::createSurfaceTarget); running a frame is a third question with a third answer, and the
 *   three change for different reasons: a device can hand out another window without the frame path changing, and a
 *   frame path can be re-implemented without touching what the device has. Today one object answers all three (see
 *   RenderBackend, which is the aggregate), and a device that splits them hands this face out itself.
 * - ONE WIRE: THE FRAME IS A VALUE. A frame reaches an executor in ONE call - executeFrame(FrameDescription,
 *   present_to) - with every pass of it in EXECUTION order, each entry carrying the pass' identity, its order, its
 *   resolved inputs and everything the pass issues (see FrameDescription / PassDraw / DrawPacket). There is no
 *   pass scope, no incremental state setter and no call order to keep: what a frame ran and what it drew is the SHAPE
 *   of the value, so the sequence rules this layer used to document cannot be violated - they cannot be expressed.
 *   The engine compiles the frame and hands that value over (see RenderEngine::frameDescription). The single-pass
 *   shape is still the same value (`singlePassFrame`); the engine is the SDK path that compiles and drives a frame.
 * - THE ORDER IS THE ENGINE'S, AND IT IS KEPT. Dependency ordering (producer before consumer, borrowed depth
 *   before its borrower) happens in the engine's scheduler, so the order the value carries IS the execution order;
 *   an executor records the entries as given and never reorders them. A host that drives one pass sees one entry
 *   and nothing to order.
 * - A FRAME IS A PARAMETER, NOT AN INTERVAL, and it NAMES ITS TARGET. executeFrame() does the frame's whole body: it
 *   acquires the next presentable image of @p present_to when the frame has one (that is what "this is a frame" means
 *   to a windowed device), records the value, presents it through @p present_to, and returns. The row of a frame that
 *   means "the default framebuffer" (a pass naming no target) resolves to @p present_to, which is why the parameter is
 *   there: one frame draws into ONE surface, and an area that has none passes none (see below). There is no beginFrame()
 *   to pair it with, no endFrame() to close it, and no tail call the driver has to remember: the frame is whole when
 *   the call returns, with or without a target.
 * - A NULL TARGET IS "THIS FRAME HAS NO WINDOW" - off-screen, which is a first-class state rather than a mode (see
 *   Capabilities::presentation): the default-framebuffer row has nothing to resolve to, nothing is acquired and
 *   nothing is presented, while the passes that name a render target still run. Such a frame is COMPLETE when
 *   executeFrame() returns - and so is a frame WITH a target: it is submitted and presented inside the call. A device
 *   that presents nothing serves only such frames, and it is the answer a display-less run gets instead of an error.
 * - WHAT A FRAME OWNS AND WHAT IT BORROWS - two rules, because a FrameDescription is both, and a value that mixes them
 *   without saying which is which is a lifetime bug waiting for its second reader.
 *   - BORROWED for the duration of executeFrame() and never owned: the description's value fields are copied into the
 *     frame (camera snapshots, state, viewport, clear and resolved input views), while its raw handles and spans point
 *     into storage the producer keeps alive for the call - the pass' `target`, `DrawPacket::content` / `source`, and
 *     every resolved input's target. The engine reuses its own storage for them (a pass' resolved input vector, a
 *     scene's command list) as soon as the call returns, so a backend that needs a borrowed handle later copies what
 *     it keeps while it is called.
 *   - OWNED, and these are the shared handles on the value: `DrawPacket::commands` (`shared_ptr`),
 *     `DrawPacket::light_values` (`sptr<const LightSet>`), `DrawPacket::program_description`, and
 *     `PassDraw::program_override_description` (both `sptr`), plus the imported `ImageSource::texture` share. They
 *     keep what they name alive for as long as the value that holds them lives - which is what lets a described frame
 *     outlive the edit that produced it - so a backend MAY keep them across the call without copying, and doing so is
 *     not a leak: the reference is the value's.
 *   - A member added later says which of the two it is, in its own comment.
 * - WHAT MAY BE RETAINED. Retained GPU state (a content view, a compiled pipeline, a sampling slot, a texture cache)
 *   is expected, but it must be keyed by the lifetime of what it serves (a pass' identity, the target's object),
 *   released by the matching release* call (see RenderDevice), and must not grow with the frame count: a long-running
 *   session has to reach a steady state. An executor must never require the host to call a release* method for
 *   correctness - the host calls them because a pass or target is gone.
 * - THREADING. ONE FRAME AT A TIME PER EXECUTOR, CHECKED; SEVERAL EXECUTORS MAY RUN AT ONCE. A call from a second
 *   thread WAITS for THIS executor's frame in flight, and a call made from the thread that is already driving one is
 *   REFUSED (`PresentOutcome::Refused`, `PrepareReport::Status::Refused`) with one diagnostic - waiting there would
 *   be the caller waiting for itself. A device that hands out drivers through `RenderDevice::createFrameDriver()` may run
 *   their frame bodies CONCURRENTLY (`.ai/design/graphics-sessions.md` S1–S7): two engines then cost two
 *   frames' worth of host time rather than two assets' worth, and what they share - content caches, allocator, targets,
 *   the diagnostic sink - is the DEVICE's to keep safe. An executor may therefore keep its per-frame state
 *   unsynchronised, but must not assume it stays on the same thread across an initialize()/shutdown() pair (see
 *   RenderDevice).
 */
class VN_GRAPHICS_API RenderFrameExecutor {
  public:
    virtual ~RenderFrameExecutor() = default;

    /** @brief Executes a whole frame from its value (see FrameDescription), resolving its default framebuffer to @p
     * present_to.
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: one frame at a time per executor, enforced by the backend gate: a second host thread waits for the frame in flight; the
     *   thread already driving one is refused with PresentOutcome::Refused and one diagnostic. Several executors may run
     *   concurrently.
     * - THE FRAME'S BODY, and the one frame entry this contract has: the engine has already compiled the frame (which
     *   pass runs when, what its inputs resolved to, what each pass issues), so this is "run THIS", not "here is one
     *   call at a time, in an order you have to know". Nothing is announced to the executor before or after this call
     *   that is about the frame - the acquisition of the next presentable image happens inside it for the target the
     *   frame names, and presenting that image is this call's last step (`PresentTarget::present` is the mechanism; the
     *   executor is the one that makes the call). A host that drives a frame therefore never presents it afterwards.
     * - WHAT IT MUST DO, in the order a frame means: record the value's passes in the execution order given (already
     *   dependency-resolved by the engine's scheduler) and execute them without reordering. An entry with a null pass
     *   is nothing to run; an entry whose description is empty is a pass that ran and issued nothing - the executor
     *   keys per-pass retained state by its identity, so that is a fact it must not confuse with "the pass was not in
     *   the frame". Then make the frame's content reach the target each pass names. How is
     *   the executor's business: an immediate-mode backend walks the value into its own command stream, a
     *   retained renderer builds a graph from it, an offline renderer traverses it - the value says what ran, never
     *   how.
     * - The value is valid for the duration of this call (see the class contract), and an executor that keeps any of
     *   it beyond the call copies what it keeps.
     *
     * @param frame      The frame to execute, with its passes in execution order (see FrameDescription).
     * @param present_to Target the frame's default framebuffer resolves to, or nullptr for a frame that has NO
     *                   window: nothing is resolved, nothing is acquired and nothing is presented, and the frame is
     *                   submitted by the time this call returns (an off-screen frame, see the class contract). A
     *                   device with a surface of its own does not take that surface by default - a caller that wants
     *                   to draw into it names the target the device handed out (RenderDevice::createSurfaceTarget).
     * @return What became of the frame's PICTURE (see PresentOutcome): #Presented when the target took it, #Skipped
     *         when the frame named no target (or the device presents nothing) - which is the off-screen form, not a
     *         failure - and #Lost when a surface was named and the picture did not reach it. A host acts on #Lost (it
     *         re-attaches); a caller that does not look at it is saying the frame's picture is not its business.
     */
    virtual PresentOutcome executeFrame(const FrameDescription& frame, rptr<PresentTarget> present_to = nullptr) = 0;

    /** @brief Prepares a frame's CONTENT ahead of time: builds what executeFrame() would have to build, without
     *         submitting anything.
     *
     * @details
     * - THREAD [ANY-THREAD WAIT]: same per-executor gate as executeFrame: another host thread waits for the frame in flight; the thread already driving one
     *   is refused with PrepareReport::Status::Refused.
     * - ONE WIRE, TWO VERBS. `prepare` takes the SAME value `executeFrame` takes - the engine compiles the frame once
     *   and hands that shape over - so there is no second description of a frame and no second grammar of what it
     *   contains. What differs is only how far the backend walks it: `prepare` stops where the CONTENT is complete
     *   (the compiled halves, the declared and sampled-input sets, the stream and texture uploads, the pipeline
     *   identities), `executeFrame` continues into recording and submission.
     * - WHY IT EXISTS. Compiling a pipeline and uploading a stream or a texture are what make a frame's first seconds
     *   janky, and a host that knows what it is about to draw can pay that cost at load time instead. The criterion
     *   is measurable: after `prepare`, a frame of the same declarations reports `CompiledPrograms::builds`, the variant
     *   pool's `created` and its own `FrameUploads` DELTAs of zero (`R23`).
     * - WHAT IT MUST NOT DO, and this is the whole risk of the entry. It must not open a frame on the surface (a
     *   windowed frame's `beginFrame` ACQUIRES the next swapchain image; an image acquired and never presented
     *   starves the next frame, and presenting it would not be a preparation any more - `P11`). It must not present
     *   or resize the swapchain, and it must not move the frame water level: `FrameProgress::submitted` and
     *   `presented` count FRAMES. Everything it touches is the VALUE side: the target's shape is read from the facts
     *   the target itself answers (a const question), never from an acquired image.
     * - THE ONE THING IT MAY SUBMIT IS A TRANSFER BATCH OF ITS OWN. Some builds cannot be recorded without a command
     *   buffer - a texture copy out of a staging buffer, the 1x1 stand-in - so an executor MAY record ONE command
     *   buffer holding nothing but transfers (copies and the layout transitions they need) and submit it on its own
     *   fence, waiting for it before returning, so that what the report counts is resident when the call answers.
     *   That batch is NOT a frame: no swapchain image, no render pass instance, no draw, no present, and the frame
     *   water level does not move. It is also not a second path - it is exactly the copies the frame would have
     *   recorded before its first render pass, made once, here, so that the frame then finds them resident and records
     *   nothing (see ADR-2026-11-14, `R23`). No work means no submit: a second prepare of an unchanged frame submits
     *   nothing.
     * - WHAT IT MAY BUILD. Anything the frame would need anyway, keyed exactly as the frame keys it, and nothing
     *   more: `prepare` answers the plan's own input, so it cannot become "compile every variant" (`P8`).
     * - A pass it cannot serve (its target has no objects yet, the tables cannot answer a program) is not an error:
     *   the rest of the frame is prepared, and the build counts say what it could not build. `passes` / `draws` keep
     *   counting it, because they are the SHAPE OF THE FRAME that was asked for (see PrepareReport), not a claim about
     *   what this backend managed to walk. The next `executeFrame` compiles what is still missing, which is the same
     *   frame it would have compiled without the call.
     * - Borrowed, exactly as in `executeFrame`: every pointer inside @p frame is valid for the duration of the call
     *   and must be copied if kept.
     *
     * @param frame      The frame to prepare, with its passes in execution order (see FrameDescription).
     * @param present_to Target the frame's default framebuffer resolves to, or nullptr for a frame that has no
     *                   window (the off-screen form). NOTHING is acquired from it: it names the surface whose shape
     *                   the plan is compiled against.
     * @return What the request did (see PrepareReport) - the counts are what THIS call built, so a second prepare of
     *         an unchanged frame answers zeros.
     */
    [[nodiscard]] virtual PrepareReport prepareFrame(const FrameDescription& frame, rptr<PresentTarget> present_to = nullptr)
    {
        (void)frame;
        (void)present_to;
        // A backend that keeps nothing compiled has nothing to prepare, and says so rather than answering zeros: the
        // two are different facts (see PrepareReport).
        return PrepareReport{ PrepareReport::Status::Unsupported };
    }

    /** @brief Gets this executor's own report about its frames (see FrameReport).
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: reads the last closed frame's published books; a caller may read while the next frame records, and the backend copies
     *   under its own answer lock.
     * - The executor is the only place that knows how a frame actually went (how many pass scopes ran, how many draws
     *   they issued, what is retained and what letting go cost, and where the frame clock is), so a host, a HUD and a
     *   gate read ITS numbers instead of counting a second time from outside - and the report is ONE answer, so "how
     *   is it going" is one question rather than three with three written-or-not flags.
     * - What the executor does not keep, it leaves DISENGAGED rather than zero: "no counters" and "a frame that
     *   counted nothing" are different answers (see FrameReport).
     *
     * @return The report, with the parts this executor keeps engaged.
     */
    virtual FrameReport frameReport() const noexcept
    {
        return {};
    }

    /**
     * @brief Selects the DEFAULT program for content this executor draws: what a drawable naming none of its own gets.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: session setting stored under the executor's own lock so a host may change it while a frame records; the program
     *   description is the value that crosses.
     * - A SESSION SETTING, not a device one: the program is resolved while the frame is recorded (see
     *   DrawPacket / PassDraw), so it belongs to the object that records the frame - and two executors handed out
     *   by one device may be told different programs (`C8`).
     * - The default implementation keeps nothing, which is the honest answer for an executor whose device has no
     *   content path of its own.
     * - A device that runs its own frames forwards the call to its own executor (see `RenderDevice::executor`), so a
     *   host that drives a device directly keeps the shape it had before this seam existed.
     *
     * @param program Program to shade program-less content with, or null for "none" (such content is then reported
     *                and skipped).
     */
    virtual void setDefaultContentProgram(sptr<const ShaderProgram> program)
    {
        (void)program;
    }
};

VN_GRAPHICS_NS_END
