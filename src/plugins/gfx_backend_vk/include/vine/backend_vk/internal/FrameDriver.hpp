#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_set>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/ContentUploadBatches.hpp>
#include <vine/backend_vk/internal/ContentDraw.hpp>
#include <vine/backend_vk/internal/ContentPlanner.hpp>
#include <vine/backend_vk/internal/DeviceReports.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/backend_vk/internal/FrameClock.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/backend_vk/internal/FrameWorkspace.hpp>
#include <vine/backend_vk/internal/FrameScratch.hpp>
#include <vine/backend_vk/internal/SubmissionTimeline.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/PrepareReport.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/backend_vk/internal/ReportEpisodes.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

class DeviceCore;

/**
 * @brief Every frame-wide refusal cause this driver reports once per episode (see ReportEpisodes).
 *
 * @details
 * - The enum IS the episode table: the enum ends with `Count`, `episodes_` is sized from it and rearmed as a set.
 * - A cause is a condition with one repair, not a place a sentence is written. Per-target claim conflicts stay in
 *   their bounded table because they are keyed by target, not by cause.
 */
enum class FrameCause : std::uint8_t
{
    FrameReentry,         ///< A frame or warm-up was started from the thread already driving one.
    NoRunnablePass,       ///< A recorded frame claimed no pass it could serve.
    Content,              ///< A draw or plan could not be recorded or prepared.
    LightsDropped,        ///< A draw announced more typed lights than the light block carries.
    PrepareForeignTarget, ///< A prepare named a target this device did not hand out.
    Count,                ///< Not a cause: the number of causes.
};

/**
 * @brief What ONE frame did: its counters, what it built and how long it took on the device.
 *
 * @details
 * - IT LIVES WITH THE FRAME DRIVER (`FrameDriver`), not with the device: `counters` / `uploads` describe the
 *   frame that just ended, and a second driver keeps its own. `progress` is a delta of the device's cumulative numbers,
 *   which is why closing the books reads both.
 * - `uploads` stays disengaged until a frame has run: an unmeasured frame must not read like an empty one.
 */
struct FrameBooks {
    vn::graphics::FrameCounters               counters{};
    vn::graphics::FrameProgress               progress{};
    std::optional<vn::graphics::FrameUploads> uploads;
    /// What the last frame cost on the device (see FrameTiming): DISENGAGED until a frame's own fence made a sampled
    /// pair readable, so a frame that did not run (or was not sampled) answers "not measured", never a stale number.
    std::optional<vn::graphics::FrameTiming> timing;
    /// What the last frame spent on the cache lock (see FrameLocking); engaged from the first frame that ends.
    std::optional<vn::graphics::FrameLocking> locking;
};

/**
 * @brief The stage a pass' timestamp boundary is written at: `ALL_COMMANDS`, because a timestamp answers "when did
 *        everything before it finish".
 *
 * @details
 * - WHAT IT REPLACES. The boundary used to be written at `TOP_OF_PIPE`, a stage that imposes no wait - so a pass' span
 *   measured when the command processor ARRIVED at the boundary, not when the pass' work was done. On a device with a
 *   command front-end that runs ahead of execution that number is queue latency; on a device that executes commands in
 *   order (a software rasteriser) it happens to look right, which is why the meaning is pinned HERE, as a value, and
 *   not only by a timing case: `VkPassTimingTest.AHeavyPassReportsMoreTimeThanACheapOne` states the property, this
 *   constant states the stage, and only the second is observable on every device.
 * - IT IS THE SAME RULE THE BARRIERS FOLLOW: a synchronisation point says what it WAITS for, and "everything" is what
 *   the end of a pass means (see `stateOf`).
 */
inline constexpr VkPipelineStageFlags2 kPassClockBoundaryStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

/** @brief The stage a frame's timestamp window STARTS at: no wait, because nothing before it is part of the frame. */
inline constexpr VkPipelineStageFlags2 kFrameClockStartStage = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;

/**
 * @brief ONE FRAME DRIVER: the command machinery a frame needs, its books, and the gate that makes them safe.
 *
 * @details
 * - WHAT IT OWNS, and why that is not the device's: a command pool, the fence a frame is waited on, the timestamp pool
 *   its GPU time is read from, its frame scratch, its recorder and head, the recording state, its books and the
 *   `FrameGate` that turns "one frame at a time" from a sentence into a check. Every one of those is written WHILE A
 *   FRAME RUNS and means nothing between frames - the definition of per-session state (see
 *   `.ai/design/graphics-sessions.md`).
 * - WHAT IT DOES NOT OWN: the Vulkan device and queue, the memory pool, the content caches, the targets, the
 *   submission timeline and the park queue. Those belong to the device (`DeviceCore`) and are shared by every
 *   session it will ever hand out; this type borrows the core through `owner_`.
 * - THE FRAME VERBS ARE HERE: `executeFrame` / `prepareFrame` / `frameReport` run a frame of THIS driver, and the
 *   device's `executor()` is its own driver. A host that asks for another driver gets another `FrameDriver`, so two
 *   engines' frames may record and submit at the same time - each over its own machinery and the device's shared
 *   caches and target tables (see `.ai/design/graphics-sessions.md`).
 * - THE DEVICE OWNS IT AND DESTROYS ITS OBJECTS (`DeviceCore`): the objects need the device's entry points and an idle
 *   queue, and `shutdown()` is the one place that has both. `create()` / `destroy()` are idempotent and manage only the
 *   driver's own Vulkan objects.
 *
 * @warning One frame at a time per driver, CHECKED (`FrameGate`): a second thread waits, a re-entrant call is refused.
 */
class VN_BACKEND_VK_API FrameDriver final : public vn::graphics::RenderFrameExecutor {
  private:
    /// The device whose services this driver borrows (it owns this object, so it outlives it). Declared FIRST so the
    /// `recorder_` member can borrow the device's caches while this object is being constructed.
    DeviceCore& owner_;

    /// One frame call's open run (defined in FrameDriver.cpp): the token, the admissions, the head, the recording
    /// state and the claims, opened in order and released in reverse on every exit by BOTH frame verbs.
    struct FrameRun;

  public:
    /**
     * @brief What `create()` refused, so the device can report which object never came up.
     */
    enum class CreateRefusal : std::uint8_t
    {
        Ok,            ///< Both objects exist (or already existed).
        NoDevice,      ///< There is no Vulkan device to create them on.
        CommandPool,   ///< `vkCreateCommandPool` refused.
        CommandBuffer, ///< `vkAllocateCommandBuffers` refused.
        Fence,         ///< `vkCreateFence` refused.
    };

  public:
    explicit FrameDriver(DeviceCore& owner_device) noexcept;

    /**
     * @brief Releases every object this driver owns (idempotent with @ref destroy).
     *
     * @details
     * - The driver owns its command pool, command buffer, fences, clock, scratch and batch handle: a driver destroyed
     *   without an explicit `destroy()` (an allocation failure after `create()`, a `unique_ptr` unwinding) still
     *   releases them. The device remains the owner of the idle queue that makes that destructor safe.
     */
    ~FrameDriver() override;

    FrameDriver(const FrameDriver&)            = delete;
    FrameDriver& operator=(const FrameDriver&) = delete;

  private:
    /**
     * @brief What one pass walk is FOR (see claimPasses): a recorded frame, or a warm-up's build.
     */
    enum class PassMode : std::uint8_t
    {
        Record,  ///< `executeFrame`: acquire the window's image, count what runs, open a rendering instance per pass.
        Prepare, ///< `prepareFrame`: build what a later frame needs, acquiring and presenting nothing.
    };

    /**
     * @brief What a pass walk answered (see claimPasses).
     */
    enum class PassWalk : std::uint8_t
    {
        Ready,      ///< At least one pass was claimed (see FrameHead::passes); the window's image, if any, is held.
        Nothing,    ///< No pass this device can run; an acquired image has already been given back.
        DeviceLost, ///< The device was lost while acquiring the window's image: the frame is over.
    };

    /**
     * @brief What claiming one pass answered (see claimWindowPass / claimTargetPass).
     */
    enum class PassClaim : std::uint8_t
    {
        Claimed,    ///< The pass' target is ready; the walker counts the pass and the slot is open.
        Skipped,    ///< The pass was left out (its reason was reported where it was found).
        DeviceLost, ///< The device was lost while acquiring the window's image: the walk ends.
    };

    /**
     * @brief Reports a re-entrant frame or warm-up refusal once per episode (see frame_reentry_report).
     *
     * @param sentence The refusal sentence, verbatim.
     */
    void reportReentry(const char8_t* sentence);

    /** @brief Creates the driver's completion fence when it is absent (after a failed reset retired the old one). */
    bool ensureCompletionFence() noexcept;

    /**
     * @brief Reports an acquisition failure of the completion fence with the stable `vk.frame.fence_failed` code.
     *
     * @param sentence The cause sentence naming what was not submitted (frame or warm-up batch).
     */
    void reportFenceFailure(const char8_t* sentence);

    /**
     * @brief Records the whole frame into `commands_` - the first half of `executeFrame` after its claims are taken.
     *
     * @details
     * - Begins the command buffer, opens the frame label and the submission timeline, resolves the frame head, runs the pass
     *   loop (`transitionSampleSources` + `recordPass` per pass), re-arms the content and light episodes, writes the
     *   present transition and the frame-end timestamp, and ends the command buffer.
     * - FALSE MEANS NOTHING WAS SUBMITTED: the begin or end failure has already reported itself and rewound the
     *   records the frame moved (the end failure also settles the run's upload batch as `Refused`); the caller
     *   answers `workspace_.recording.unrunOutcome()`.
     * - The run's upload batch is armed once the command buffer has begun and before the frame head resolves, so an
     *   exit after that point always settles the batch through `FrameRun` (see its settlement rule).
     *
     * @param run The frame's open run (armed before uploads may record; settled on the end failure).
     * @return true when the command buffer closed and the frame may be submitted.
     */
    bool recordFrame(FrameRun& run);

    /**
     * @brief Transitions the sources one pass samples into SHADER_READ_ONLY before the pass begins.
     *
     * @details
     * - The sampled colour attachments, the source's depth picture and the shadow map, each moved once per pass and
     *   each logged in `workspace_.recording.moved_layouts` so a frame that never reaches the queue puts the records back
     *   exactly (see rewindUnrunFrame).
     *
     * @param pass The pass whose sampled sources to transition.
     */
    void transitionSampleSources(const FrameHead::Pass& pass);

    /**
     * @brief Records one pass: its label, its attachments, its draws and its closing timestamp.
     *
     * @details
     * - `resolveAttachmentOps`, the borrowed-depth lender log, `target.begin` / `window_written`, the draw scope, the
     *   packet loop (refusals, fullscreen and content recording, light counts), `target.end`, the pass' timestamp
     *   boundary and the label close.
     *
     * @param pass       The claimed pass to record.
     * @param pass_index Its index in the frame head (the timestamp boundary's slot).
     */
    void recordPass(const FrameHead::Pass& pass, std::size_t pass_index);

    /**
     * @brief Submits the recorded frame on the device queue, waits for its fence and closes the frame's books.
     *
     * @details
     * - The window semaphores are attached only when the frame acquired an image (`workspace_.recording.window_acquired`); the
     *   submit itself is `DeviceCore::submitAndWait`.
     * - On `completed`: counts the completion, reads the frame's timing (`readPassTimings`) and publishes the frame's
     *   builds. The run's upload batch is settled with the outcome's verdict (or `Refused` when no fence could be
     *   acquired); a frame that did not complete is rewound and, unless the device was lost, reported as
     *   `vk.frame.did_not_complete`.
     *
     * @param run The frame's open run; its `submitted` is set from the outcome.
     * @return true when the frame's command buffer ran to completion.
     */
    bool submitFrame(FrameRun& run);

    /**
     * @brief Reads the frame's sampled timestamp pair and per-pass segments (see FrameTiming / PassTiming).
     *
     * @details
     * - Engages only when the frame sampled the timestamps (`workspace_.recording.per_pass_clock`); the query pool is read once, and
     *   a failed read or a non-advancing pair answers nullopt rather than a made-up number.
     *
     * @param pass_count How many pass boundaries the frame recorded (2 + pass_count queries).
     * @return The timing when the frame sampled and the read succeeded; nullopt otherwise.
     */
    std::optional<vn::graphics::FrameTiming> readPassTimings(std::uint32_t pass_count);

    /**
     * @brief Presents the frame's picture, or answers `workspace_.recording.unrunOutcome()` when it did not run.
     *
     * @details
     * - The answer is the frame's promise, not the image's hold (see FrameRecording::picture_owed). A present that
     *   found the device gone is classified once through `noteDeviceLost`; a presented frame counts
     *   `books_.progress.presented`.
     *
     * @param completed Whether the frame's submission completed (from `submitFrame`).
     * @return The frame's present outcome.
     */
    vn::graphics::PresentOutcome presentFrame(bool completed);

    /**
     * @brief Puts back every record the frame moved when the frame never reached the queue.
     *
     * @details
     * - This frame's own attachment sets go back to `Undefined` (`target.rewind()` per pass); a sampled source's and
     *   a shadow map's pictures go back to exactly their previous layout in reverse order; and the acquired window
     *   image is given back (keeping the frame's promise).
     */
    void rewindUnrunFrame() noexcept;

    /**
     * @brief Runs the warm-up's transfer batch: closes its command buffer, submits it when it has work and classifies
     *        the result.
     *
     * @details
     * - An end-buffer failure reports `vk.prepare.batch_not_closed` and answers false; zero pending uploads submits
     *   nothing and answers true; otherwise `DeviceCore::submitAndWait` runs, `close.submitted` takes the outcome's
     *   answer and a batch that did not complete and did not lose the device reports `vk.prepare.batch_not_run`.
     *
     * @param run The warm-up's open run, whose `submitted` the submit outcome sets.
     * @return true when the warm-up's fill is provably complete (or no work had to be submitted).
     */
    std::optional<ContentBatchVerdict> submitWarmupBatch(FrameRun& run);

    /**
     * @brief Claims one window pass: the presenter rules, the acquire and the window report episodes.
     *
     * @details
     * - Opens the pass slot on @p head when the pass is claimed.
     *
     * @param draw      The pass' draw.
     * @param entry     The frame's pass entry (for the declared inputs).
     * @param mode      Record acquires an image; Prepare only asks whether the chain is ready.
     * @param claims    This frame's target claims (sampled targets are claimed here).
     * @param head      Receives the claimed pass.
     * @param recording The frame's state (window, refusals, acquired image).
     * @return Claimed, Skipped, or DeviceLost when the acquire found the device gone.
     */
    PassClaim claimWindowPass(const vn::graphics::PassDraw& draw,
                              const vn::graphics::FrameDescription::Pass& entry,
                              PassMode mode,
                              TargetTable::Claims& claims,
                              FrameHead& head,
                              FrameRecording& recording);

    /**
     * @brief Claims one off-screen pass: the target claim, the sampled-target claims, the lender claim and the build.
     *
     * @param draw      The pass' draw.
     * @param entry     The frame's pass entry (for the declared inputs).
     * @param claims    This frame's target claims.
     * @param head      Receives the claimed pass.
     * @param recording The frame's state (refusals).
     * @return Claimed or Skipped.
     */
    PassClaim claimTargetPass(const vn::graphics::PassDraw& draw,
                              const vn::graphics::FrameDescription::Pass& entry,
                              TargetTable::Claims& claims,
                              FrameHead& head,
                              FrameRecording& recording);

    /**
     * @brief Claims @p sampled for this frame; reports a lost claim once per (target, episode) and marks the pass refused.
     *
     * @param claims    This frame's target claims.
     * @param recording The frame's state (refusals).
     * @param sampled   The target to claim, or null (answers true).
     * @return true when the target is this frame's (or null); false when another driver holds it.
     */
    bool claimSampled(TargetTable::Claims& claims, FrameRecording& recording, const vn::graphics::RenderTarget* sampled);

    /**
     * @brief Claims every sampled target a pass names (full-screen sources and declared inputs).
     *
     * @param claims    This frame's target claims.
     * @param recording The frame's state (refusals).
     * @param draw      The pass' draw.
     * @param entry     The frame's pass entry.
     * @return true when every sampled target was claimed; false when one was not.
     */
    bool claimPassSamples(TargetTable::Claims& claims, FrameRecording& recording, const vn::graphics::PassDraw& draw, const vn::graphics::FrameDescription::Pass& entry);

    /**
     * @brief Reports that a pass lost a target claim: said once per (target, episode) and marks the pass refused.
     *
     * @details
     * - ONE RULE FOR THE THREE CONFLICT SITES (a drawn target, a sampled target, a depth lender): the episode set
     *   deduplicates by target, and both flags (`claim_refused` / `refused_pass`) say the same thing to the frame end
     *   that closes the episode when a frame completes without one.
     *
     * @param target    The target whose claim was lost.
     * @param recording The frame's state (the refusal is marked on it).
     * @param sentence  The conflict sentence for this pathway.
     */
    void reportClaimConflict(const vn::graphics::RenderTarget* target, FrameRecording& recording, const char8_t* sentence);

    /**
     * @brief Reports one packet refusal through this driver's content episode and opens it for the frame end.
     *
     * @details
     * - Shared by the recorded frame and the warm-up: the refusal value carries its own code and category, and the
     *   episode is the driver's (a frame whose draws all resolve closes it at the end).
     *
     * @param refusal The packet's refusal (must be refused).
     */
    void reportContentRefusal(const ContentRefusal& refusal);

    /**
     * @brief Marks the last pass that writes each off-screen target (see `resolvesSampleBuffers`).
     *
     * @param head The claimed passes; each non-final writer of a target gets `markLaterWriter()`.
     */
    void markLaterWriters(FrameHead& head) noexcept;

  public:
    vn::graphics::PresentOutcome executeFrame(const vn::graphics::FrameDescription& frame, vn::graphics::PresentTarget* present_to) override;
    vn::graphics::PrepareReport  prepareFrame(const vn::graphics::FrameDescription& frame, vn::graphics::PresentTarget* present_to) override;
    vn::graphics::FrameReport    frameReport() const noexcept override;
    /**
     * @brief The default content program is a FRAME setting (see RenderFrameExecutor): this driver keeps its own, so two drivers handed out by one device may
     *   shade program-less content differently (`C8`).
     */
    void setDefaultContentProgram(vn::sptr<const vn::graphics::ShaderProgram> program) override;

    /** @brief Creates the objects a frame needs (idempotent; safe again after `destroy()`). */
    [[nodiscard]] CreateRefusal create();

    /**
     * @brief Creates this driver's frame scratch over the device's layouts (after the caches exist).
     *
     * @details
     * - A SEPARATE STEP, because the scratch borrows the three descriptor-set layouts and those belong to
     *   `Device::initialize`'s content step: `create()` runs first (command pool, fence, driver id), the caches are
     *   built next, and this is called immediately after them.
     * - IT ALSO OPENS THIS DRIVER'S UPLOAD BATCH (`ContentUploadBatches::open` through
     *   `ContentCaches::openUploadBatch`): once this returns true, `uploadBatch()` holds the id the image and stream
     *   caches key this driver's staging and bookkeeping by. An empty handle (host allocation failure) refuses the
     *   scratch and destroys what `scratch_.create` built, so a failed driver leaves nothing behind.
     *
     * @return true when the descriptor pool and the uniform ring exist.
     */
    [[nodiscard]] bool createScratch();

    /**
     * @brief Destroys this driver's frame scratch only, leaving its command machinery in place (idempotent).
     *
     * @details
     * - THE EXPLICIT FIRST TEARDOWN STAGE: the scratch's descriptor pool holds sets allocated against the caches'
     *   layouts, so the device calls this before it destroys the caches (see `Device::shutdown()`); `destroy()` calls
     *   it first as well.
     * - IT ALSO CLOSES THIS DRIVER'S UPLOAD BATCH (destroying its `ContentBatchHandle` closes both participant books),
     *   so `uploadBatch()` answers 0 once the scratch is gone.
     */
    void destroyScratch() noexcept;

    /** @brief Destroys the driver's objects (idempotent): the device is idle and nothing can still name them. */
    void destroy() noexcept;

    /**
     * @brief Gets this driver's texture-upload batch: the id the image cache releases when THIS driver's fence passed.
     *
     * @details
     * - ONE BATCH PER DRIVER (`C2`): a frame and its warm-up record their copies into the same book and wait on the
     *   same fence, so the batch whose completion publishes them is the driver's.
     * - THE COORDINATOR MINTS THE ID (`ContentUploadBatches::open`): `createScratch()` opens this driver's batch and
     *   `destroyScratch()` closes it; each unit consumes the same id and keeps its own book across the driver's frames.
     *
     * @return The id `createScratch()` opened (never 0), or 0 when no scratch exists (before `createScratch()` or
     *         after `destroyScratch()`).
     */
    ContentBatchId uploadBatch() const noexcept
    {
        return upload_batch_.id();
    }

    /**
     * @brief Gets how many times the frame head's reusable storage had to GROW (see FrameHead::storageGrows).
     *
     * @return The cumulative growth count (0 before the first frame).
     */
    std::uint64_t frameHeadStorageGrows() const noexcept;

    /** @brief Gets what the recording path spent (see RecordingNumbers). */
    RecordingNumbers recordingNumbers() const noexcept;

    /**
     * @brief The frame scratch's witnesses (see ContentCacheCounters): uniform ring builds, descriptor set
     *        builds and sets live now.
     */
    struct ScratchNumbers {
        std::uint64_t ring_builds{ 0 }; ///< Uniform rings created, cumulative (one in a steady session).
        std::uint64_t set_builds{ 0 };  ///< Descriptor sets BUILT, cumulative - a cache miss, not a draw.
        std::uint64_t sets_live{ 0 };   ///< Descriptor sets cached NOW.
    };

    /** @brief Gets the frame scratch's witnesses (see ScratchNumbers). */
    ScratchNumbers scratchNumbers() const noexcept;

  private:
    /**
     * @brief Reads the device content caches' cumulative numbers for this frame's own book delta.
     *
     * @details
     * - The cache coordinator is device-level; the DELTA (which builds this frame caused) is a frame report fact, so
     *   the mapping lives with the frame driver that closes the books rather than on `DeviceCore`.
     *
     * @return The snapshot (see `ContentTotals`).
     */
    ContentTotals contentNumbers() const noexcept;

    /**
     * @brief Resolves the SHADOW MAP a pass samples out of what it declared - the facts only, no commands.
     *
     * @details
     * - WHICH INPUT: the first one whose TARGET says it is a shadow map (`RenderTarget::shadowOf`), whose depth this
     *   device actually built and whose host left promotable, and whose producer published how to read it
     *   (`producerViewProjection().has_value()`) - the SDK's rule, restated here because this backend consumes the
     *   frame value directly. A G-buffer's depth is not a shadow: a target nobody stated a light for is skipped.
     * - WHY IT TAKES NO COMMANDS: this is the RESOLUTION - which record, which view, whose light, which matrix - and
     *   it runs where the frame resolves its READ SET (`resolveReadSet`), with the frame's lends in hand and under the
     *   target map's own lock. The transition the picture needs IS a command, so it stays in the record loop, where
     *   the pass slot already owns the record and no lock is taken.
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
     * @brief Closes one frame's books: what the frame built is the difference from @p before.
     *
     * @param before   The content numbers when the frame opened.
     * @param counters The frame's own recording counters (passes, draws).
     */
    void closeFrameBooks(const ContentTotals& before, const vn::graphics::FrameCounters& counters) noexcept;

    /**
     * @brief Claims the passes this frame will run, and states WHAT EACH ONE DRAWS INTO.
     *
     * @details
     * - ONE WALKER FOR BOTH FRAME VERBS (`G1` / `G5`). "Which passes can this device run" and "which claims does each
     *   pass take" used to be answered twice - once for a recorded frame, once for a warm-up - and the warm-up's copy
     *   had already lost three of the four claims (the depth LENDER, a full-screen source, a declared input). A pass
     *   walk is one rule, so it is one function, and @p mode states only what the WALKER does with its answer.
     * - WHAT IT CLAIMS, AND WHY EACH ONE. The target a pass draws into (rebuilding a target is the claim holder's verb);
     *   every target it SAMPLES (a full-screen source, a declared input - the sampler takes the same lease the drawer
     *   does); and the LENDER of a borrowed depth (two drivers writing one image is what a claim prevents, and the
     *   lender's ONE layout record would otherwise be written from two threads). A lost claim skips THAT pass, reports
     *   once per episode, and leaves the rest of the frame running.
     * - THE WINDOW'S IMAGE IS ACQUIRED HERE, in @ref PassMode::Record only, and the walk GIVES IT BACK on every answer
     *   that is not @ref PassWalk::Ready: an acquire is a pair with a present, and a walk that claimed no pass has
     *   nothing that would present it.
     * - IT WRITES THE FRAME FACTS INTO @p head (`FrameHead::Pass`: the entry, the draw, the pass target) and counts what
     *   the frame states it ran (`FrameCounters`, from the frame's SHAPE - a pass with no effect is not a scope).
     *
     * @param frame      The frame whose passes to claim (borrowed).
     * @param window     The presenter this device handed out (see resolvePresenter), or null for no window.
     * @param mode       Whether this walk is for a recorded frame or a warm-up.
     * @param claims     This frame's target claims (the caller owns it and its release point).
     * @param head       Receives one slot per runnable pass, in the frame's order.
     * @param recording  Receives the frame's own state (window, counters, refusals).
     * @return @ref PassWalk::Ready with at least one pass claimed, @ref PassWalk::Nothing, or @ref PassWalk::DeviceLost.
     */
    PassWalk claimPasses(const vn::graphics::FrameDescription& frame,
                         WindowTarget* const                   window,
                         PassMode                              mode,
                         TargetTable::Claims&                  claims,
                         FrameHead&                            head,
                         FrameRecording&                       recording);

    /**
     * @brief Resolves the frame's READ SET - each full-screen packet's source record and each pass' shadow map - into
     *        the claimed pass slots.
     *
     * @details
     * - ONE RESOLUTION PER FRAME, WITH THE WRITE SET. `claimPasses` already CLAIMS what a pass reads
     *   (a full-screen source, a declared input), so another driver cannot draw into it meanwhile; what it did not do is
     *   KEEP the record, so the record loop asked the target map again - per pass and per source, under the map's lock,
     *   on the one path the head/record split exists to keep lock-free - and a release landing between the claim and
     *   that second call took the picture away from a frame that had already claimed it.
     * - IT RUNS AFTER THE WHOLE WALK, not inside it, because two facts are frame-wide: the record an earlier pass
     *   samples may be the one a LATER pass' `ensure` built (a ping-pong pass reads last frame's picture), and a depth a
     *   LATER pass lends decides whether an EARLIER pass' declared input is a sampleable map (`lent_depths`).
     * - THE PASS SLOT OWNS WHAT IT RESOLVED (`FrameHead::Pass::sources` / `shadow_map`), so the park keeps the record
     *   alive until the frame ends and the record loop reads values instead of the table.
     *
     * @param head      The claimed passes (their read slots are filled).
     * @param recording The frame's state: the lends are collected here first, and the read set is resolved against them.
     */
    void resolveReadSet(FrameHead& head, FrameRecording& recording);

    /**
     * @brief Resolves @p present_to to a window THIS device handed out, or null.
     *
     * @details
     * - WHAT IT ANSWERS: the target whose acquired image a pass that names no target draws into. A frame that names no
     *   presenter presents nowhere (a first-class state: an offline bake); one that names a target this device never
     *   handed out is a wiring defect each verb reports its own way.
     * - THE SURFACE LIST IS PROTECTED BY THE BODY GATE (see DeviceCore): every caller of this holds at least a SHARED
     *   lease, and every writer holds it EXCLUSIVE.
     *
     * @param present_to The target the frame named, or null.
     * @return The window, or null when the frame names none or a foreign one.
     */
    WindowTarget* resolvePresenter(vn::graphics::PresentTarget* present_to) const noexcept;

    /**
     * @brief Resolves every claimed pass' plans and texture uploads, under ONE hold of the cache lock.
     *
     * @details
     * - THE ONE RESOLUTION POINT (`R23`): a frame and a warm-up ask the caches the same question through this call, so
     *   a warm-up cannot build something the frame would not ask for - and a texture a warm-up uploaded is found
     *   resident by the frame that follows.
     * - EVERY UPLOAD IS RECORDED HERE, into this driver's command buffer, BEFORE any rendering instance begins (see
     *   C5): a buffer-to-image copy and its layout transition are not legal inside one. The warm-up's batch buffer is
     *   the same buffer, which is why it must be begun before this call.
     * - THE DEFAULT PROGRAM IS A VALUE FOR ONE RESOLUTION (see program_mutex_): a host may announce another one while
     *   this runs, and a plan that read the field twice could compile two variants of one answer.
     *
     * @param head         The claimed passes (their plans are filled) and the frame-level texture facts.
     * @param frame_admissions This frame's geometry admissions (see FrameAdmissions).
     */
    void resolveFrameHead(FrameHead& head, FrameAdmissions& frame_admissions);

    /**
     * @brief Packs every resolved batch record and indirect command into the frame batch data buffer and copies it.
     *
     * @return true when the frame batch data is ready or no batch ABI draw was present.
     */
    [[nodiscard]] bool packBatchFrame();

  private:
    VkCommandPool command_pool_{ VK_NULL_HANDLE };
    ///
    /// THE FRAME'S COMMAND BUFFER, and therefore the driver's: a frame BEGINS it (the pool resets it), records into it
    /// and submits it - one buffer per driver, one frame at a time, exactly like the fence and the query pool beside it
    /// (`G1`: the frame machinery is one object's). Allocating one per frame was a driver call pair per frame and a
    /// failure branch a host could do nothing about.
    VkCommandBuffer commands_{ VK_NULL_HANDLE };
    VkFence         completion_{ VK_NULL_HANDLE };
    /// Fences whose wait/reset failed and which must not be reused; destroyed with the driver after the device is idle.
    std::vector<VkFence> retired_fences_{};
    /// This driver's GPU timestamp clock (pool ownership, cadence, boundary writing and loss-routing readback).
    FrameClock    clock_{};
    ///
    /// THE BOOKS THIS FRAME IS WRITING, owned by the thread that runs the frame (see FrameBooks): the frame body
    /// increments them as it goes - a submit, a fence, a present, a timestamp read - and `closeFrameBooks` publishes the
    /// whole value as the frame's answer. A host never reads this field.
    FrameBooks books_{};
    ///
    /// THE FRAME'S ANSWER TO "HOW DID IT GO", as the host reads it (see frameReport): the last CLOSED frame's books,
    /// copied out under `books_mutex_` by `closeFrameBooks`. It exists because the alternative is what this backend did
    /// before - a host reading the live `books_` while the frame thread incremented them - and "read it only after
    /// waitForFrame" was a rule every host had to know, with nothing in the interface saying so (`G7`: the frame's
    /// numbers are the frame's answer, so they are published with it, exactly like PresentRecord and the pass costs).
    FrameBooks answered_books_{};
    /// Guards `answered_books_`; the frame thread writes it once per frame, any host thread reads it.
    mutable std::mutex books_mutex_{};
    /// The program content without one of its own is drawn with, taken as a VALUE when it was announced.
    vn::sptr<const vn::graphics::ShaderProgramDescription> default_program_{};
    /// Guards `default_program_`: a host may announce a program while this driver's frame reads it (S6c-2).
    mutable std::mutex program_mutex_{};
    ///
    /// THIS DRIVER'S FRAME-WIDE REFUSAL EPISODES (see ReportEpisodes and FrameCause): each cause reports once per
    /// episode. They are per DRIVER because two drivers' frames may both be in flight - one shared episode would let
    /// one engine's refusal silence the other's, and would be a data race besides.
    ReportEpisodes<FrameCause> episodes_{};
    /// The ONE-FRAME-AT-A-TIME gate: one per driver, which is what will make two of them concurrent (see FrameGate).
    FrameGate frames_{};
    /// Debug-utils regions this driver opened, cumulative (see Device::recordingNumbers).
    std::uint64_t debug_labels_{ 0U };
    ///
    /// The targets whose claim conflict was already reported in this episode (see TargetTable): a pass that
    /// lost its target says so ONCE, and a frame/prepare that completes without a conflict ends the episode.
    std::unordered_set<const vn::graphics::RenderTarget*> claim_conflicts_{};
    /// This driver's id in the submission timeline (see SubmissionTimeline).
    FrameDriverId driver_id_{ 0 };
    bool          driver_id_live_{ false };
    /// This driver's upload batch handle (see `uploadBatch()`): opened by `createScratch()`, closed by `destroyScratch()`.
    ContentBatchHandle          upload_batch_{};

    /**
     * @brief THIS DRIVER'S frame scratch: the uniform ring its draws write constants into, and the descriptor pool
     *        (with the set cache) they bind.
     *
     * @details
     * - IT IS THE DRIVER'S, NOT THE DEVICE'S (`G1`, and `.ai/design/graphics-sessions.md` §3.1.3): two frames' slices
     *   must not interleave, while the CACHES (compiled programs, uploaded streams, pipelines) are exactly what a
     *   second driver wants to share. `createScratch()` builds it once the device's layouts exist.
     */
    FrameScratch scratch_{};
    /// THIS DRIVER'S recorder: turns one draw description into commands, over the device's caches and `scratch_`.
    /// It owns neither, and it is constructed after both are in place (see the constructor).
    ContentDraw recorder_;
    /// THIS DRIVER'S frame-head resolver: resolves a frame's commands and draws into plans over the device's caches.
    /// It owns nothing (the three units are the caches') and is constructed beside the `recorder_`.
    ContentPlanner planner_;
    /// THE REUSABLE PER-FRAME VALUES (see FrameWorkspace): head, recording state, claims, admissions, barrier tally
    /// and transaction book staging. Its storage lives here so capacities survive across frames; a frame transaction
    /// opens it and clears every frame-local record on every exit.
    FrameWorkspace workspace_{};
    /// The frame's batch record device buffer and descriptor set, refreshed by packBatchFrame and read during recording.
    VkBuffer        frame_batch_buffer_{ VK_NULL_HANDLE };
    VkDescriptorSet frame_batch_set_{ VK_NULL_HANDLE };
};

VN_BACKEND_VK_NS_END
