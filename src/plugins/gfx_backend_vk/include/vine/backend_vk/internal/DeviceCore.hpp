#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/DeviceReports.hpp>
#include <vine/backend_vk/internal/DeviceWindows.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/PipelineCacheFile.hpp>
#include <vine/backend_vk/internal/ReadbackStaging.hpp>
#include <vine/backend_vk/internal/RetirementQueue.hpp>
#include <vine/backend_vk/internal/SubmissionTimeline.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ReportOnce.hpp>

VN_BACKEND_VK_NS_BEGIN

class FrameDriver;

/**
 * @brief One snapshot of the content path's cumulative numbers (a frame's own delta is the difference of two).
 */
struct ContentTotals {
    std::uint64_t stream_builds{ 0 };
    std::uint64_t stream_bytes{ 0 };
    std::uint64_t program_builds{ 0 };
    std::uint64_t pipeline_builds{ 0 };
    std::uint64_t texture_builds{ 0 };
    std::uint64_t texture_bytes{ 0 };
    /// The cache lock's cumulative numbers: the frame's own use of the lock is the difference of two (see FrameLocking).
    std::uint64_t cache_lock_acquisitions{ 0 };
    std::uint64_t cache_lock_waits{ 0 };
};

/**
 * @brief Builds a diagnostic about the DEVICE itself: severity, category, stable code and the sentence.
 *
 * @details
 * - NO SUBJECT AND NO LIMIT: these reports are about the session or the pool, not about one object, and their numbers
 *   are in the sentence when there are any.
 * - The shape is the same as `targetDiagnostic` on purpose: a coded report is built by a helper and handed to
 *   `reportDiagnostic`, so the code is visible in the report call - which is what the gate scans for.
 *
 * @param severity How bad it is.
 * @param category The coarse class.
 * @param code     The stable identifier of the cause.
 * @param message  The human sentence (with the numbers in it).
 * @return The diagnostic, ready to hand to `reportDiagnostic`.
 */
inline vn::graphics::RenderDiagnostic
deviceDiagnostic(const vn::graphics::DiagnosticSeverity severity, const vn::graphics::DiagnosticCategory category, const char8_t* code, vn::String message)
{
    vn::graphics::RenderDiagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.category = category;
    diagnostic.code     = vn::String(code);
    diagnostic.message  = std::move(message);
    return diagnostic;
}

/**
 * @brief WHAT THE DEVICE SHARES BETWEEN ITS DRIVERS AND ITS HOST VERBS: the Vulkan handles, the memory pool, the
 *        content caches, the target table, the `DeviceWindows` window half, the submission timeline and the locks.
 *
 * @details
 * - WHY IT IS ONE OBJECT (`G1`, `.ai/design/vk-backend.md` §2.11). The device is a pool of frame drivers, and
 *   the state that outlives any one driver - the `VkInstance` / `VkDevice` / queue, the memory allocator, the content
 *   caches, the target table, the `DeviceWindows` window half, the submission timeline and the retirement queue, the host
 *   verb gate and the diagnostic episodes - is shared by all of them. This type owns and protects that shared state,
 *   so a `Device` verb and a `FrameDriver` frame both act on one owner instead of reaching into a `Device`'s private
 *   members.
 * - WHAT IT IS NOT. It does not own the frame machinery: command pool, fence, query pool, scratch, recorder, frame head,
 *   recording state, books and the per-driver gate belong to `FrameDriver`. It contains the drivers the device owns
 *   (its own `session` and the `extra_sessions` lent through `createFrameDriver()`), and it prepares and destroys
 *   their objects - it does not run a frame.
 * - LOCK ORDER. The locks here are local to one question and never nest on the hot path: the `body_gate` admits frame
 *   bodies (SHARED) and serialises host verbs (EXCLUSIVE); `timeline_mutex` protects the submission timeline and the retirement queue;
 *   `queue_submit_` protects the Vulkan queue's external synchronization; `report_mutex` protects the host's diagnostic
 *   sink; `reentry_mutex` protects the host-reentry episode's flag. The target table and the content caches own their
 *   own locks. A release (`releaseLater`) runs with no frame body and no cache lock held, so a parked act can take
 *   the timeline or the pool's own lock without inverting an order.
 * - THE DEVICE'S TWO DIAGNOSTIC FACTS. `report()` forwards a built diagnostic to the host through the sink the
 *   `Device` installs; `noteDeviceLost()` and `noteMemoryRefusal()` are the device's ONE classification points for a
 *   driver result and an allocation outcome.
 * - TEST DOORS. `refuse_submit` and `device_lost` are the device's own answers observed by tests; the doors that
 *   flip them are `Device` verbs.
 */
class VN_BACKEND_VK_API DeviceCore final {
  public:
    /**
     * @brief The memory pool's refusals, one episode per class (see DeviceCore::noteMemoryRefusal).
     *
     * @details
     * - ONE EPISODE PER CLASS, not one for "memory failed": an exhausted heap and a driver that refused for its own
     *   reason are different facts with different repairs, and an episode that covered both would swallow the second.
     *   `DeviceLost` is not here - it goes through `device_lost_report`, the session's own episode.
     * - THEY END WHEN AN ALLOCATION SUCCEEDS (`Ok` reports re-arm them), which is where the condition ends rather than
     *   at shutdown.
     */
    struct MemoryReports {
        /// The device heap is exhausted: releasing content may help (a warning a host can act on).
        vn::graphics::ReportOnce out_of_memory;
        /// The resource is larger than any single allocation this device creates: it must shrink, not wait.
        vn::graphics::ReportOnce beyond_allocation_limit;
        /// The buffer is larger than the device's `maxBufferSize`: it must shrink, and no allocation was ever asked for.
        vn::graphics::ReportOnce beyond_buffer_limit;
        /// `vkAllocateMemory` refused for a reason that is neither a lost device nor an exhausted heap.
        vn::graphics::ReportOnce driver_refused;
        /// This device has no memory type that serves the resource's usage.
        vn::graphics::ReportOnce no_type;
        /// A resource asked for zero bytes: a content defect.
        vn::graphics::ReportOnce invalid_request;
        /// `allocate` before `open`: a wiring defect.
        vn::graphics::ReportOnce not_open;
        /// The pool contradicted its own invariant: a defect in the allocator.
        vn::graphics::ReportOnce internal;

        /** @brief Ends every memory episode: an allocation worked, so the pool can allocate again. */
        void rearmAll() noexcept
        {
            out_of_memory.rearm();
            beyond_allocation_limit.rearm();
            beyond_buffer_limit.rearm();
            driver_refused.rearm();
            no_type.rearm();
            invalid_request.rearm();
            not_open.rearm();
            internal.rearm();
        }
    };

    /**
     * @brief What one @ref submitAndWait did: the submission's number, the driver's two answers and the evidence rules
     *        applied to them.
     *
     * @details
     * - ONE VALUE, NOT A PAIR OF CALLS: the caller reads all of these together to decide its books, its publish and its
     *   refusal sentence (see submitAndWait).
     */
    struct SubmissionOutcome {
        std::uint64_t submission{ 0 };      ///< Submission sequence number; 0 = never numbered (the door was armed).
        VkResult      submit{ VK_SUCCESS }; ///< `vkQueueSubmit2`'s answer (or the door's refusal).
        VkResult      wait{ VK_SUCCESS };   ///< `vkWaitForFences`'s answer (`submission`'s submit result when not submitted).
        bool          submitted{ false };   ///< The queue accepted the command buffer.
        bool          completed{ false };   ///< The fence signalled: the command buffer ran to completion.
        bool          lost{ false };        ///< A result was `VK_ERROR_DEVICE_LOST` and `noteDeviceLost` classified it.
    };

  public:
    DeviceCore();
    ~DeviceCore();
    DeviceCore(const DeviceCore&)            = delete;
    DeviceCore& operator=(const DeviceCore&) = delete;

  public:
    /**
     * @brief Brings up the session: instance, surfaces, physical device, logical device, memory pool and caches
     *        (see `.ai/design/vk-backend.md` §2.2).
     *
     * @details
     * - THE STEPS AND THEIR TRANSIENT FACTS LIVE IN `SessionOpen` (`DeviceLifecycle.cpp`): the bring-up reads every
     *   device limit once, and nothing it reads survives the call unless the session owns it.
     * - A REFUSAL IS CLEANED UP BY THE CALLER: a step reports its own diagnostic and answers false, and the caller's
     *   close() releases whatever was built (`Device::initialize()`'s one failure exit).
     *
     * @return true when the session is up; false at the first refusing step.
     */
    [[nodiscard]] bool open();

    /**
     * @brief Ends the session and releases everything it owns, in the shut-down order (§2.2 / P14).
     *
     * @details
     * - TAKES `body_gate` EXCLUSIVE: a host verb called from inside a frame body gets an empty lease and the
     *   `vk.device.reentry` refusal naming `shutdown()`, instead of tearing down under a running frame.
     * - IDEMPOTENT: safe before open() and after a previous close(); every step skips a null object.
     * - CALLED BY `Device::shutdown()` AND `~DeviceCore()`: a core destroyed without an explicit shutdown still
     *   tears down in order.
     */
    void close();

  public:
    /**
     * @brief Forwards one built diagnostic to the host's sink under the device's report lock.
     *
     * @param diagnostic The diagnostic to hand over.
     */
    void report(const vn::graphics::RenderDiagnostic& diagnostic) const
    {
        const std::lock_guard<std::recursive_mutex> held(report_mutex);
        report_sink(diagnostic);
    }

    /**
     * @brief Reports the host-reentry refusal once per episode: a host verb called from inside a frame body.
     *
     * @details
     * - ONE SENTENCE PER DEVICE, naming the verb: every host verb answers the same refusal, and a host needs to hear
     *   it once rather than discover a call that did nothing.
     *
     * @param verb The verb's name, as the sentence names it (for example `u8"setRenderTarget()"`).
     */
    void reportHostReentry(const char8_t* verb);

    /**
     * @brief Takes the exclusive host-verb gate for @p verb and reports a re-entrant refusal once (see @ref body_gate).
     *
     * @details
     * - THE ONE SPELLING OF "A HOST VERB OWNS THE GATE" (`G1` / `G6`): a host verb enters `body_gate` EXCLUSIVELY - it
     *   waits for the frames in flight - and a call from a frame body's thread gets an empty lease, answers its own
     *   refusal value, and reports ONE `vk.device.reentry` naming @p verb through @ref reportHostReentry. Every host
     *   verb calls this, so the rule and the sentence that names the refused verb are stated once.
     * - A READBACK IS THE ONE EXCEPTION: it takes the gate itself and answers `Failed` with no report (see
     *   `Device::readColorImage`), because a sink calling back into the device is a host protocol violation rather
     *   than a device fact for the frame's diagnostic channel.
     *
     * @param verb The verb's name, as the refusal sentence names it (for example `u8"memoryStats()"`).
     * @return The exclusive lease; empty when this thread already holds the gate (the refusal was reported).
     */
    [[nodiscard]] FrameGate::Exclusive enterHostVerb(const char8_t* verb);

    /**
     * @brief Forwards one message the Vulkan loader or a validation layer produced.
     *
     * @details
     * - Called from the debug-utils callback at any point of the session (bring-up or a frame): the layer speaks
     *   whenever the backend's Vulkan usage is wrong. The severity is the layer's, the category is `InitFailed` (the
     *   device-level class the validation guard counts), and it reaches the host on this device's diagnostic route
     *   like any other report.
     *
     * @param severity_flags `VkDebugUtilsMessageSeverityFlagBitsEXT` value, as an integer.
     * @param text           The layer's message, or null.
     */
    void reportDriverMessage(int severity_flags, const char* text);

    /**
     * @brief Classifies a queue/acquire/present result: `VK_ERROR_DEVICE_LOST` ends the session and is reported once.
     *
     * @details
     * - A LOST DEVICE IS NOT A FAILED OPERATION. Every other failed result leaves this session usable (a refused
     *   submit is reported and the next frame tries again), while a lost device cannot answer another frame at all -
     *   so the answer a host needs is a different one: `initialized()` stops answering true, frames are skipped
     *   without touching the device, and the rebuild path is `shutdown()` + `initialize()` (`initialize()` also
     *   performs it on its own when it finds a lost session).
     * - Report ONCE per session: the sentence names the call that saw it, and a host polling frames after the loss
     *   must not be flooded with the same fact.
     *
     * @param result The `VkResult` of the call (any value; only `VK_ERROR_DEVICE_LOST` is classified as a loss).
     * @param what   The call's name, used in the sentence ("vkQueueSubmit", "vkQueuePresentKHR").
     * @return true when @p result was `VK_ERROR_DEVICE_LOST` (the session is now marked over).
     */
    bool noteDeviceLost(VkResult result, const char* what);

    /**
     * @brief Turns one allocation's outcome into this backend's ONE answer for it (see MemoryRefusalReport).
     *
     * @details
     * - THE ONE CLASSIFICATION POINT FOR MEMORY, the same way `noteDeviceLost` is the one for queue work. The pool
     *   reports every allocation here (see `MemoryAllocator::setFailureSink`), which is what makes it impossible for an
     *   allocation site to drop the reason: `allocate` has six callers and they only need "did it work".
     * - WHAT EACH CLASS BECOMES: `DeviceLost` takes `noteDeviceLost` (so the session ends once, however many
     *   allocations see it); `OutOfMemory` is a warning a host can act on by releasing content; `DriverRefused` is an
     *   error naming the driver's own result; `NoType` says this device cannot host the resource; the two wiring
     *   defects are reported as such rather than as memory pressure.
     * - `Ok` RE-ARMS THE EPISODES: an allocation that worked says the pool can allocate again, which is where the
     *   condition ends (the repository's `ReportOnce` rule).
     * - The sentence carries the numbers a host can act on: what was asked, which memory type served it, and the
     *   pool's reserved / used bytes at that moment.
     *
     * @param report The pool's account of one allocation (see MemoryRefusalReport).
     */
    void noteMemoryRefusal(const MemoryRefusalReport& account);

    /**
     * @brief Registers a new frame driver in the submission timeline and answers its id (see SubmissionTimeline::addDriver).
     *
     * @return The driver's id, for every table that keys by `FrameDriverId`.
     */
    [[nodiscard]] FrameDriverId addFrameDriver() noexcept
    {
        const std::lock_guard<std::mutex> timeline_held(timeline_mutex);
        return timeline.addDriver();
    }

    /**
     * @brief Unregisters a frame driver from the submission timeline (see SubmissionTimeline::removeDriver).
     *
     * @param driver The id @ref addFrameDriver answered.
     */
    void removeFrameDriver(FrameDriverId driver) noexcept
    {
        const std::lock_guard<std::mutex> timeline_held(timeline_mutex);
        timeline.removeDriver(driver);
    }

    /**
     * @brief Opens a frame token in the frame-token timeline (see SubmissionTimeline::begin), under the timeline lock.
     *
     * @return The frame token the frame's guard spends on every exit.
     */
    [[nodiscard]] FrameToken beginFrame() noexcept
    {
        const std::lock_guard<std::mutex> timeline_held(timeline_mutex);
        return timeline.begin();
    }

    /**
     * @brief Spends the frame token on every exit and lets the park queue run (see SubmissionTimeline and RetirementQueue).
     *
     * @param token     The token @ref beginFrame returned.
     * @param submitted Whether the frame's commands reached the queue (submitted) or not (abandoned).
     */
    void finishFrame(FrameToken token, bool submitted) noexcept
    {
        const std::lock_guard<std::mutex> timeline_held(timeline_mutex);
        if (submitted) {
            timeline.submitted(token);
        }
        else {
            timeline.abandoned(token);
        }
        retirement.advance(timeline);
    }

    /**
     * @brief Numbers a queue submission (see SubmissionTimeline::noteSubmission), under the timeline lock.
     *
     * @return The submission's sequence number.
     */
    [[nodiscard]] std::uint64_t noteSubmission() noexcept
    {
        const std::lock_guard<std::mutex> timeline_held(timeline_mutex);
        return timeline.noteSubmission();
    }

    /**
     * @brief Reports a submission as complete (see SubmissionTimeline::noteCompletion), under the timeline lock.
     *
     * @param submission The number @ref noteSubmission answered.
     */
    void noteCompletion(std::uint64_t submission) noexcept
    {
        const std::lock_guard<std::mutex> timeline_held(timeline_mutex);
        timeline.noteCompletion(submission);
    }

    /**
     * @brief Submits one command buffer on the device queue, waits for its fence and applies the submission's evidence
     *        rules - the ONE spelling of the submit/wait protocol.
     *
     * @details
     * - VULKAN 1.3 SUBMIT FORM (`VkCommandBufferSubmitInfo` + `VkSubmitInfo2`): the wait semaphore info is attached only
     *   when @p wait_semaphore is not null (its stage is @p wait_stage); the signal semaphore info is attached only
     *   when @p signal_semaphore is not null, at `VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT` (a signal's stage mask is not
     *   consulted, but it must be a valid value).
     * - THE QUEUE LOCK IS PRIVATE TO THIS TYPE: `queue_submit_` is taken for the `vkQueueSubmit2` call only - the fence
     *   wait stays outside it, which is what keeps two frames' device time overlapping.
     * - THE DOOR AND THE NUMBER: one `refuseNextSubmit` is consumed before numbering; an armed door answers
     *   `VK_ERROR_OUT_OF_HOST_MEMORY` with `submission == 0`. `noteSubmission()` runs inside the lock, so the numbers
     *   follow the queue's order.
     * - COMPLETION EVIDENCE (the one rule): `submission != 0 && (completed || !submitted)` calls `noteCompletion`. A
     *   completed submission is proven; a submission the queue never took is proven at once (nothing it named will
     *   execute); a submitted buffer whose fence did not signal stays pending.
     * - THE FENCE IS RESET ONLY WHEN COMPLETED (`VUID-vkResetFences-pFences-01123`): a refused submit never associated
     *   it, and a failed wait leaves it on an unfinished queue command.
     * - A FAILURE IS CLASSIFIED HERE: when not completed, `noteDeviceLost` classifies the submit and the wait results;
     *   @ref SubmissionOutcome::lost says whether either was `VK_ERROR_DEVICE_LOST`.
     *
     * @param commands         The command buffer to submit.
     * @param fence            The fence the submission signals and this call waits on.
     * @param wait_semaphore   The semaphore the submission waits on, or `VK_NULL_HANDLE`.
     * @param wait_stage       The wait semaphore's stage (ignored when @p wait_semaphore is null).
     * @param signal_semaphore The semaphore the submission signals, or `VK_NULL_HANDLE`.
     * @return What the submit, wait, evidence and loss classification answered.
     */
    [[nodiscard]] SubmissionOutcome submitAndWait(VkCommandBuffer       commands,
                                                  VkFence               fence,
                                                  VkSemaphore           wait_semaphore   = VK_NULL_HANDLE,
                                                  VkPipelineStageFlags2 wait_stage       = 0,
                                                  VkSemaphore           signal_semaphore = VK_NULL_HANDLE) noexcept;

    /**
     * @brief Runs one readback copy's submit-and-wait under the device's queue lock (see ReadbackStaging::run).
     *
     * @details
     * - THE ONE READER OF `queue_submit_` FOR A READBACK: the staging unit stays seam-free and does not see the lock
     *   (`C10`), so the device hands it the queue and its own external-synchronization lock.
     *
     * @param staging The copy to run (its command buffer is already recorded).
     * @return What the end / submit / wait answered.
     */
    StagingRunResult runStaging(ReadbackStaging& staging) noexcept;

    /**
     * @brief Counts one destructive device idle (see RetirementQueue::noteDeviceWait), under the timeline lock.
     */
    void noteDeviceWait() noexcept
    {
        const std::lock_guard<std::mutex> timeline_held(timeline_mutex);
        retirement.noteDeviceWait();
    }

    /**
     * @brief Reads the retirement queue's numbers, under the timeline lock.
     *
     * @return The numbers at this moment.
     */
    RetirementNumbers retirementNumbers() const noexcept
    {
        const std::lock_guard<std::mutex> timeline_held(timeline_mutex);
        RetirementNumbers                 numbers;
        numbers.pending      = retirement.pending();
        numbers.released     = retirement.released();
        numbers.device_waits = retirement.deviceWaits();
        return numbers;
    }

    /**
     * @brief Releases every parked object now (see RetirementQueue::releaseAll): the device is idle at shutdown.
     *
     * @details
     * - The cache retirement seam is cleared first so a release that runs cannot park another object behind a queue
     *   that is being emptied.
     */
    void releaseAllParked();

    /** @brief Consumes a pending `refuseNextSubmit` (one submission only). */
    [[nodiscard]] bool takeSubmitRefusal() noexcept
    {
        return refuse_submit.exchange(false, std::memory_order_relaxed);
    }

    /**
     * @brief Runs @p destroy once NO frame may name the object: every submitted command buffer that named it has
     *        completed, and no value this device lent still holds it.
     *
     * @details
     * - TWO WINDOWS, ONE DECISION (ADR-2026-11-24-residency-borrowing). The park answers "has the work that named it
     *   completed" (the device's submission watermark); @p named answers "does a value still name it" - a pass handle,
     *   a record a frame reads, an entry a frame resolved, a host verb's own share. The second window is real and not
     *   academic: OFF-SCREEN frame bodies overlap (see `FrameDriver::executeFrame`), so one engine's frame can complete
     *   - and run this - while another is still recording.
     * - THE PARK'S OWN SHARE IS NOT A HOLDER. The queued act holds the object, so it sees "one reference" when nobody
     *   but the park holds it, and it asks again at a later frame end when it sees more - there is no spin, because
     *   the only owners are frame bodies and host verbs, and every frame end is another chance to ask.
     * - WITHOUT EVIDENCE IT IDLES: a release with no armed queue has no parking window it could trust, so any body
     *   still recording is waited out (the body gate) and the device is idled - and the idle is COUNTED. A queue that
     *   is armed never takes this path.
     *
     * @param destroy What to run when the object may go (it keeps the object alive for the parked act).
     */
    void releaseLater(std::function<void()> destroy);

    /**
     * @brief Parks @p destroy behind both windows (see the short overload).
     *
     * @param named   A weak view of the object; empty means "the park's own share is the last one by construction".
     * @param destroy What to run when the object may go (it keeps the object alive for the parked act).
     */
    void releaseLater(std::weak_ptr<const void> named, std::function<void()> destroy);

    /**
     * @brief Opens a named region on @p commands, when this session resolved the extension (see `Device::debugMarkers`).
     *
     * @details
     * - WHAT IT IS FOR: a capture tool builds its pass tree out of these labels; without them the frame is one anonymous
     *   command stream and every conclusion a host reads from `FrameReport` has to be matched to commands by hand. The
     *   names are the frame's own (`RenderPass::name`), so the tool's tree and the host's report agree.
     * - NOTHING HAPPENS WITHOUT THE EXTENSION: no label, no count, and the caller's cost is one comparison.
     *
     * @param commands The command buffer being recorded.
     * @param name     The region's name (null matches nothing).
     * @param color    The region's colour, RGBA in [0, 1].
     * @return true when a label was opened, so the caller closes it (and counts it).
     */
    bool beginLabel(const VkCommandBuffer commands, const char8_t* const name, const float (&color)[4]) const noexcept;

    /** @brief Closes the region @ref beginLabel opened (a no-op without the extension). */
    void endLabel(const VkCommandBuffer commands) const noexcept;

    /** @brief Reads the content path's cumulative numbers (see ContentTotals). */
    ContentTotals contentNumbers() const noexcept;

    /**
     * @brief Resolves the SHADOW MAP a pass samples out of what it declared - the facts only, no commands.
     *
     * @details
     * - WHICH INPUT: the first one whose TARGET says it is a shadow map (`RenderTarget::shadowOf`), whose depth this
     *   device actually built and whose host left promotable, and whose producer published how to read it
     *   (`producerViewProjection().has_value()`) - that is the SDK's rule, restated here because this backend consumes
     *   the frame value directly. A G-buffer's depth is not a shadow: a
     *   target nobody stated a light for is skipped, which is the defect the rule exists to prevent.
     * - WHY IT TAKES NO COMMANDS (`K7`, review 9): this is the RESOLUTION - which record, which view, whose light, which
     *   matrix - and it runs where the frame CLAIMS its passes (see `FrameDriver::claimPasses`), with the frame's lends
     *   in hand and under the target map's own lock. The transition the picture needs IS a command, so it stays in the
     *   record loop, where the pass slot already owns the record and no lock is taken.
     * - IT ANSWERS THE RECORD TOO: the pass slot keeps the map alive, so a release announced after the claim parks the
     *   map instead of taking it away from a frame that is still going to sample it (R6).
     *
     * @param inputs The pass' resolved inputs, in declaration order.
     * @param lent   The depths THIS frame lends to another target (see RenderTarget::shareDepth); such an image cannot
     *               be a sampled picture and a pass' depth attachment at once, so it is skipped. A small span, scanned
     *               linearly: a frame lends a handful at most, and the claim path allocates nothing.
     * @param record Receives the record the map is read from; cleared when the pass samples no readable map.
     * @param out    Receives the binding; empty (`view == VK_NULL_HANDLE`) when the pass samples no readable map.
     * @return true when a map was resolved.
     */
    bool resolveShadowSource(std::span<const vn::graphics::ImageSource>   inputs,
                             std::span<const vn::graphics::RenderTarget*> lent,
                             std::shared_ptr<TargetObjects>&              record,
                             ShadowSource&                                out) const;

    /**
     * @brief Notes every residency kind into @p ledger (see frameReport).
     *
     * @details
     * - EVERY KIND, ALWAYS: a row's existence is how a host learns this backend accounts for that kind, so a kind
     *   this device retains nothing of is reported as `live = 0` rather than left out.
     * - `Materials` is that kind here, and it is MEASURED rather than missing: material values are written into each
     *   frame's own scratch (see FrameScratch), so nothing survives a frame - `live` and `bytes` are both a real 0.
     */
    void noteResidency(vn::graphics::ResidencyLedger& ledger) const;

    /**
     * @brief Gets the Vulkan handles and the memory pool a window target borrows from this session.
     *
     * @details
     * - ONE VALUE THE TWO WINDOW STEPS SHARE: `Device::createSurfaceTarget` attaches a target made after the session
     *   is up, and `DeviceWindows::attachSurfaces` binds the targets a session brought up (see WindowDevice).
     * - Call it only when the session is up: before `initialize()` and after `shutdown()` the handles are null.
     *
     * @return The aggregate (borrowed; the device owns every object it names).
     */
    WindowDevice windowDevice() noexcept;

    /**
     * @brief Publishes @p value as this device's whole capabilities value (see @ref capabilities).
     *
     * @details
     * - ONE WHOLE VALUE, NOT FIELD BY FIELD: `Device::capabilities()` is askable from any thread (`N6`), so a reader
     *   must never see a half-written struct while bring-up or teardown moves it (review 48 F1).
     * - Bring-up assembles the value locally and calls this once; `close()` publishes an empty one.
     *
     * @param value The value to publish (an empty one when the session ends).
     */
    void publishCapabilities(const vn::graphics::Capabilities& value) noexcept;

    /**
     * @brief Gets the last published capabilities value, whole (safe from any thread, `N6`).
     *
     * @details
     * - The presentation bit is not part of it: `DeviceWindows::presenting()` is its one source and the caller merges
     *   it (see `Device::capabilities`).
     *
     * @return A consistent snapshot of the device's capability value.
     */
    vn::graphics::Capabilities capabilities() const noexcept;

    /**
     * @brief Installs the host sink every built diagnostic is forwarded to (see @ref report).
     *
     * @param sink The host's diagnostic route; the `Device` facade installs it once at construction.
     */
    void setReportSink(std::function<void(const vn::graphics::RenderDiagnostic&)> sink)
    {
        report_sink = std::move(sink);
    }

    /** @brief Answers whether the logical device exists and has not been lost (the readback verbs' session gate). */
    bool deviceUp() const noexcept
    {
        return device != VK_NULL_HANDLE && !device_lost.load(std::memory_order_relaxed);
    }

    /** @brief Answers whether the calling thread is currently inside one of this device's frame bodies. */
    bool insideFrameBody() const noexcept
    {
        return body_gate.heldByThisThread();
    }

    /** @brief Takes the exclusive host gate for a readback, which answers its own refusal value instead of reporting. */
    [[nodiscard]] FrameGate::Exclusive enterReadbackGate() noexcept
    {
        return body_gate.enterExclusive();
    }

    /** @brief Gets the device's off-screen target table (the readback verbs look records up through it). */
    TargetTable& targets() noexcept
    {
        return target_table;
    }

    /** @brief Gets the device's off-screen target table for a const reader. */
    const TargetTable& targets() const noexcept
    {
        return target_table;
    }

    /**
     * @brief Opens one readback's staging copy against this session's device, pool and queue family.
     *
     * @param staging The copy to open.
     * @param bytes   Bytes the copy needs.
     * @return What `ReadbackStaging::open` answered.
     */
    [[nodiscard]] StagingRefusal openReadbackStaging(ReadbackStaging& staging, VkDeviceSize bytes) noexcept
    {
        return staging.open(device_table, device, allocator, queue_family, bytes);
    }

  private:
    friend class Device;
    friend class FrameDriver;
    class SessionOpen;

    ///
    /// THE QUEUE'S EXTERNAL SYNCHRONIZATION (Vulkan: host access to a `VkQueue` must be serialized). Two drivers submit
    /// on two threads (S6c-2), and a readback submits from the host's - so every `vkQueueSubmit` and `vkDeviceWaitIdle`
    /// runs under this lock. It is held for the DRIVER CALL ONLY: the fence wait, where the time goes, stays outside,
    /// which is what keeps two frames' device time overlapping.
    ///
    /// `vkQueuePresentKHR` is the one queue call that does not take it: a window frame holds `body_gate` EXCLUSIVELY, so
    /// no other submitter can be inside while it presents (see executeFrame).
    mutable std::mutex queue_submit_{};

    /**
     * @brief Parks @p destroy behind both windows (see releaseLater); called with the timeline lock held.
     *
     * @param named    A weak view of the object, or empty.
     * @param destroy  The release act (keeps the object alive while it is parked).
     * @param when     The submission timeline this window is dated against.
     * @return true when the act was parked; false when the queue cannot park at all (see parkingAvailable).
     */
    [[nodiscard]] bool parkRelease(std::weak_ptr<const void> named, std::function<void()> destroy, const SubmissionTimeline& when);

  private:
    /// Build-refusal episode for a prepare naming a foreign target.
    vn::graphics::ReportOnce prepare_target_report{};
    /// The memory pool's refusal episodes, one per class (see DeviceCore::noteMemoryRefusal).
    MemoryReports memory_reports{};

    /// The sink a built diagnostic is handed to: the `Device` installs its `RenderDiagnostic` route here.
    std::function<void(const vn::graphics::RenderDiagnostic&)> report_sink{};

    /// THE DEVICE'S OWN FRAME DRIVER: it owns the command machinery, the frame books and the gate.
    std::unique_ptr<FrameDriver> session{};
    /// Every OTHER driver a host borrowed (see Device::createFrameDriver); the device owns them too.
    std::vector<std::unique_ptr<FrameDriver>> extra_sessions{};
    ///
    /// THE DEVICE'S TWO LOCKS, ONE FOR EACH QUESTION.
    /// - `body_gate` answers "may any frame body run while this verb runs?" (see graphics::FrameGate). FRAME BODIES
    ///   TAKE IT SHARED, so two drivers record and submit at the same time (S6c-2); a frame that PRESENTS takes it
    ///   EXCLUSIVE (the swapchain is one device resource), and so do the host verbs that cannot overlap a frame - a
    ///   readback, a target release, a teardown, the diagnostic readers. A host verb called from a frame body's thread
    ///   gets an EMPTY lease and answers a refusal (see `reportHostReentry`) instead of deadlocking.
    ///   `releaseContent` deliberately does not take it: its objects are parked against the watermark (R6).
    /// - `timeline_mutex` serialises the device's submission timeline and park queue (P4). Both are single-threaded
    ///   value types (see SubmissionTimeline / RetirementQueue); a device with two drivers is their lock, and every
    ///   use of the timeline happens inside it - the reference never escapes.
    mutable FrameGate body_gate{};
    mutable std::mutex              timeline_mutex{};
    /// One report at a time at the host's sink: frames on two threads both report, and the sink is the host's.
    /// RECURSIVE because the sink itself may call back into the device (a host verb from a diagnostic sink is exactly
    /// the re-entry case `reportHostReentry` answers): that call reports on the same thread, and a plain mutex would
    /// turn the case into a deadlock instead of a refusal.
    mutable std::recursive_mutex report_mutex{};
    ///
    /// THE HOST-REENTRY EPISODE (see `body_gate`): a host verb called from a frame body's thread is refused, and the
    /// reason is the same for every verb - so it is said ONCE per device, naming the verb that was refused. The flag is
    /// a plain bool, so ask-and-set happens under `reentry_mutex`; the report itself happens AFTER that mutex is
    /// dropped, because the host's sink may call back into the device and would otherwise meet a mutex it holds.
    vn::graphics::ReportOnce host_reentry_report{};
    mutable std::mutex       reentry_mutex{};
    /// Guards the published capabilities value: a reader is any thread (see @ref capabilities) while bring-up and
    /// teardown publish it whole (`publishCapabilities`).
    mutable std::mutex caps_mutex{};
    /// The creation input (`DeviceDesc`) and the capabilities this device reports (`Capabilities`; written only
    /// through `publishCapabilities`, read through `capabilities`, and the presentation bit answers from
    /// `windows.presenting()`). The window half takes no lock of its own: a frame or host verb that reaches it holds
    /// `body_gate`; its bring-up is `initialize()`'s (see `DeviceWindows`).
    vn::graphics::DeviceDesc   desc{};
    vn::graphics::Capabilities caps{};

    VkInstance               instance{ VK_NULL_HANDLE };
    VkDebugUtilsMessengerEXT messenger{ VK_NULL_HANDLE };
    VkPhysicalDevice         physical{ VK_NULL_HANDLE };
    VkDevice                 device{ VK_NULL_HANDLE };
    VkQueue                  queue{ VK_NULL_HANDLE };
    std::uint32_t            queue_family{ 0U };

    bool validation{ false };
    ///
    /// THE DEBUG-UTILS ENTRY POINTS this session could resolve (see Device::debugMarkers): null when the loader has no
    /// `VK_EXT_debug_utils`, which is the only case in which the frame path names nothing to a capture tool. They are the
    /// SAME extension the validation messenger uses, so a session that reports is exactly a session that can label.
    PFN_vkCmdBeginDebugUtilsLabelEXT debug_label_begin{ nullptr };
    PFN_vkCmdEndDebugUtilsLabelEXT   debug_label_end{ nullptr };
    PFN_vkSetDebugUtilsObjectNameEXT debug_object_name{ nullptr };
    /// The device-level entry points (volk declares no free functions for them, see the include note).
    VolkDeviceTable                  device_table{};
    VkPhysicalDeviceMemoryProperties memory{};

    /**
     * @brief The session's device memory: EVERY resource's slices come from here (see MemoryAllocator).
     *
     * @details
     * - ONE POOL PER SESSION, not per subsystem: the attachments, textures, streams, the ring, staging and readbacks
     *   would otherwise each search the memory types themselves and each create a `VkDeviceMemory` per resource - the
     *   count `maxMemoryAllocationCount` limits.
     * - OPENED RIGHT BEFORE THE CONTENT PATH and closed right after the last resource was released: it borrows the
     *   device and the entry points, so it must not outlive `vkDestroyDevice`.
     */
    MemoryAllocator allocator{};

    /**
     * @brief The persisted pipeline cache (see PipelineCacheFile): where the HOST said files may live, and what the
     *        session's file did.
     *
     * @details
     * - THE DIRECTORY COMES FROM `DeviceDesc::cache_directory` and is empty unless a host stated one (or the plugin's
     *   application data directory was defaulted by its factory). An empty directory is "keep nothing", not a fault.
     * - THE KEY IS READ FROM THE DEVICE, ONCE, at initialize(): vendor / device / driver / API / `pipelineCacheUUID`,
     *   which is the identity a pipeline cache is only valid for.
     * - `cache_books` is the session's answer (see PipelineCacheReport); it is reset when a session starts and
     *   KEPT when it ends, because the save is part of the ending.
     */
    std::filesystem::path cache_directory{};
    PipelineCacheKey      cache_key{};
    PipelineCacheReport   cache_books{};

    /// The sample counts the device's COLOUR and DEPTH attachments both offer, as Vulkan spells them
    /// (`VK_SAMPLE_COUNT_*_BIT`): one target has one sample count, so a count either attachment cannot do is a count
    /// this device cannot build (see `TargetTable::ensure`).
    std::uint32_t supported_sample_counts{ VK_SAMPLE_COUNT_1_BIT };

    /// Whether this device can resolve a multisampled DEPTH *the way this backend states it*. Dynamic rendering makes the
    /// resolve a field (`resolveMode` / `resolveImageView`) instead of a structure, but the MODE is the device's answer:
    /// `VK_RESOLVE_MODE_SAMPLE_ZERO_BIT` in `supportedDepthResolveModes`, the only one no multisampled draw can change.
    /// Asked once in `initialize`, refused per shape in `TargetTable::ensure`.
    bool depth_resolve_supported{ false };

    /// Whether this device answers PIPELINE CREATION FEEDBACK (Vulkan 1.3 or `VK_EXT_pipeline_creation_feedback`): the
    /// one observable that says a pipeline came out of the persisted cache rather than being compiled again.
    bool creation_feedback{ false };

    /**
     * @brief The device's clock TICK, in nanoseconds (`VkPhysicalDeviceLimits::timestampPeriod`).
     *
     * @details
     * - THE TICK IS THE DEVICE'S; THE QUERY POOL IS THE DRIVER'S (see `FrameDriver`). A frame's GPU time is one
     *   pair of queries written around its command buffer, and which pool holds them is a per-driver fact - while what
     *   a tick is worth is a property of this GPU that never changes.
     * - A clock the session cannot USE stays 0, its drivers keep no pool, and the report answers timing DISENGAGED
     *   rather than a fabricated zero (see FrameTiming): the chosen family reported no timestamp bits, or the device a
     *   zero period (the one rule is `queueWritesTimestamps`, review 30).
     */
    float timestamp_period{ 0.0F };

    /**
     * @brief The chosen queue family's timestamp answer (`VkQueueFamilyProperties::timestampValidBits`, review 30).
     *
     * @details
     * - THIS FAMILY, NOT THE DEVICE: `timestampComputeAndGraphics` is the device-wide floor ("all graphics and compute
     *   queues support at least 36 bits"), and reading the floor's absence as "this queue cannot" left the frame timing
     *   off on devices whose chosen graphics family does support timestamps. Vulkan defines the family's value as 0
     *   (no support) or 36..64, and `queueWritesTimestamps` is the one place the pair (bits, period) becomes a decision.
     * - IT NEVER CHANGES for the session: the family is chosen once in `initialize`, and the one queue every frame
     *   records on is created from it.
     */
    std::uint32_t timestamp_valid_bits{ 0 };

    /// THE CONTENT PATH, DEVICE HALF: compiled programs, uploaded streams, pipelines, the shared layouts and the
    /// image cache. The frame's own half (the uniform ring and the descriptor pool) is each driver's `FrameScratch`.
    ContentCaches caches{};

    /// The window half: the window system, the Probe own window, the presented targets and the presentation state
    /// (`DeviceWindows`; its declaration order owns the surfaces-before-connections lifetime order).
    DeviceWindows windows{ *this };

    /**
     * @brief The device's submission timeline and its park queue: WHEN an object a host released may really be destroyed.
     *
     * @details
     * - ONE TIMELINE, ONE PARK QUEUE: whether a buffer or an image may be destroyed is a question about the WHOLE
     *   device, because every frame reads the same objects - so the answer cannot live in a session.
     * - THE TIMELINE IS THE DEVICE'S, NOT A SESSION'S: every submit takes the next number from it (inside the queue's
     *   external-synchronization lock, so the numbers follow the queue's own order) and reports that number's proof
     *   after the fence. Nothing here is per-driver, which is what makes an idle driver harmless (see SubmissionTimeline).
     * - Frames in flight on this device today: one, because `executeFrame` submits and waits inside the call. The
     *   park's window is derived from that number (see `retirement.setSlots`).
     * - `releaseAll()` at shutdown is what makes the parked releases run at all: parking exists to wait for evidence,
     *   and a device being torn down has produced it by idling.
     */
    SubmissionTimeline timeline{};
    RetirementQueue retirement{ 0 };
    ///
    /// THE DEVICE'S OFF-SCREEN TARGETS, one object (see TargetTable): the map from a host target to the images it
    /// became, the per-frame leases two drivers contend for, and the release that parks what it removed. Device-level
    /// because a target outlives every session and is exactly what two of them can contend for.
    TargetTable target_table{};
    /// Frames in flight on this device today: one, because `executeFrame` submits and waits inside the call.
    static constexpr std::uint32_t kFramesInFlight = 1U;

    /// True once a queue/acquire/present call answered `VK_ERROR_DEVICE_LOST`: the session is over (see
    /// DeviceCore::noteDeviceLost), so `initialized()` stops answering true and the host rebuilds it. ATOMIC because a
    /// host reads it while another session's frame is the thread that writes it.
    std::atomic<bool> device_lost{ false };
    ///
    /// WHETHER THE NEXT SUBMISSION ANSWERS A PLAIN FAILURE (see `Device::refuseNextSubmit`): the reaching-into-a-driver
    /// door exists because "the queue refused it" is otherwise unreachable, and the contracts that follow from it are
    /// the ones a failed frame owes a host.
    std::atomic<bool> refuse_submit{ false };

    ///
    /// WHETHER THE NEXT initialize() FAILS ONCE THE INSTANCE AND ITS SURFACES EXIST (see
    /// `Device::refuseNextInitializeAfterInstance`): the bring-up failure a healthy machine cannot produce, so the
    /// no-device teardown order `shutdown()` owes is reachable from a test. Read once by the bring-up, between the
    /// instance and the device, so no thread other than the one calling `initialize()` touches it.
    bool refuse_initialize_after_instance{ false };

    /// One report for the loss itself, whatever number of calls saw it afterwards (the session is the episode).
    vn::graphics::ReportOnce device_lost_report{};
    /// Guards the loss episode: two frames may both see the loss on two threads (S6c-2); the atomic bool says WHETHER,
    /// this says WHO reports it.
    mutable std::mutex loss_mutex{};

    /// How many nodes a release announcement let go, cumulative (a frame's own number is 0 - see FrameUploads).
    /// ATOMIC because two host threads may release at the same time now that releases do not take the body gate.
    std::atomic<std::uint64_t> released_nodes{ 0 };
};

VN_BACKEND_VK_NS_END
