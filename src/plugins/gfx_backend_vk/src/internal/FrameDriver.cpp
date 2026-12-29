#include <vine/backend_vk/internal/FrameDriver.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/ContentDraw.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentRefusal.hpp>
#include <vine/backend_vk/internal/DeviceChoice.hpp>
#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/DynamicRendering.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/backend_vk/internal/FrameRecording.hpp>
#include <vine/backend_vk/internal/FrameScratch.hpp>
#include <vine/backend_vk/internal/ImageLayout.hpp>
#include <vine/backend_vk/internal/RetirementQueue.hpp>
#include <vine/backend_vk/internal/SubmissionTimeline.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/backend_vk/internal/WindowTarget.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/PrepareReport.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticSeverity;
using vn::graphics::DrawPacket;
using vn::graphics::FrameDescription;
using vn::graphics::ImageSource;
using vn::graphics::PassDraw;
using vn::graphics::PresentOutcome;
using vn::graphics::PresentTarget;
using vn::graphics::RenderTarget;

namespace
{

/**
 * @brief How often the GPU timestamp clock is sampled: every Nth frame, starting with the first (see `timestamps_`).
 *
 * @details
 * - MEASURED, NOT GUESSED: writing the timestamp pair and reading it back costs ~0.8 ms per frame on this machine's
 *   software rasteriser (median 8.30 ms with the timestamps off, 9.01-9.20 ms with them on, three runs each). A production
 *   backend samples timestamps for exactly that reason - a HUD needs a value per second, not per frame.
 * - THE COST IS THE SAMPLED FRAMES' ALONE: with 30, a steady frame pays the timestamp queries once in thirty, and the frames in
 *   between answer `FrameReport::timing` DISENGAGED rather than repeating the last value (a report describes the
 *   frame that just ended - see FrameTiming).
 */
constexpr std::uint64_t kTimestampSampleFrames = 30U;

} // namespace

/**
 * @brief One frame call's OPEN RUN: the frame token, the admissions, the head, the recording state and the target
 *        claims, opened in order and released in reverse on EVERY exit by BOTH frame verbs.
 *
 * @details
 * - ONE VALUE FOR TWO VERBS (`G1` / `G6`). `executeFrame` and `prepareFrame` used to open the same five obligations
 *   with different local guards (`Run` plus a token closer for a frame, three nested closers declared inside the
 *   warm-up) - two orderings a change to one could miss in the other. A single value opens them in the one order the
 *   frame needs (`token -> admissions -> head/recording -> claims`) and releases them in reverse (`claims -> head and
 *   recording -> admissions -> books -> token`), so every early return leaves the driver as it found it (`G3`).
 * - `publishes_books` SEPARATES A FRAME FROM A WARM-UP: a recorded frame snapshots the content totals and closes its
 *   `FrameBooks` on exit (`closeFrameBooks`); a warm-up answers a `PrepareReport` of its own and must leave the last
 *   frame's closed report untouched, so it shares the token, admissions, head, recording and claims but not the books.
 * - `submitted` is set by `submitFrame` / `submitWarmupBatch` from `SubmissionOutcome::submitted`; the destructor
 *   spends the frame token last, after the books and claims, and `finishFrame` lets the park queue run (see
 *   `FrameTimeline` and `RetirementQueue`). Leaving a token open would run two frames as one and stall every parked
 *   release.
 * - `claims()` is what `claimPasses` walks against (see `TargetTable::Claims`); it opens and releases the driver's
 *   one reusable claim set, so the held-target storage survives across frames.
 */
struct FrameDriver::FrameRun {
    FrameDriver&           driver;
    const bool             publishes_books;
    FrameToken             token{ 0 };
    ContentTotals          before{};
    bool                   submitted{ false };

    FrameRun(FrameDriver& session, const FrameDescription& frame, const bool books)
      : driver(session)
      , publishes_books(books)
      , token(session.owner_.beginFrame())
    {
        // THE FRAME'S BOOKS OPEN HERE AND CLOSE ON EVERY EXIT (see closeFrameBooks): the report always describes the
        // frame that just ended - an empty one included - and the upload numbers are this frame's own delta.
        before = driver.owner_.contentNumbers();
        // A FRAME'S DEVICE TIME STARTS DISENGAGED (see FrameTiming): only a reading of this frame's own pair may
        // engage it, so a frame that never reached the queue - or reached it and did not finish - answers "not
        // measured" instead of the previous frame's number. Stated at the START rather than on the failure path because
        // every exit has to answer the same way, and one statement true before all of them makes that true by
        // construction. A warm-up does not touch a frame's books.
        if (publishes_books) {
            driver.books_.timing.reset();
        }
        // THIS FRAME'S ADMISSIONS (F4): the geometries it resolves are asked of the DEVICE's residency table in this
        // driver's name, a build it wins is PUBLISHED below once the fence says the fill is provably complete, and a
        // competitor's temporary copy dies with this object (see FrameAdmissions). The book is this driver's
        // and is reused: `begin()` keeps its memo and lists, and the guard clears them on every return.
        driver.frame_admissions_.begin(driver.driver_id_);
        // THE PASSES THIS FRAME WILL RUN ARE CLAIMED BY ONE WALKER, SHARED WITH THE WARM-UP (see claimPasses): "which
        // passes can this device run, and which claims does each take" has ONE answer, so a warm-up cannot miss a
        // claim a frame must take - or build what a frame would not run (`G1` / `G5`).
        driver.frame_head_.beginFrame(frame.passes.size());
        driver.recording_.clear();
        // THIS FRAME'S TARGET CLAIMS: the driver's one set is reopened here, keeping the held-target storage across
        // frames, and every early return below releases it in the destructor (`P3`).
        driver.target_claims_.open(driver.owner_.target_table, driver.driver_id_);
    }

    ~FrameRun()
    {
        // THE RELEASES RUN IN REVERSE OF THE OPENS (see the constructor): the target claims go first, then the frame's
        // hold on the records it read and wrote, then the admissions, then the books (a recorded frame), then the token.
        driver.target_claims_.releaseAll();
        // THE FRAME'S HOLD ON ITS TARGETS ENDS WITH THE FRAME (see PassTarget and FrameHead::Pass): the pass slots
        // keep the records this frame draws into AND the ones it reads (its full-screen sources, its shadow map), and
        // the park's turn runs at a frame end - dropping them here (on every return) is what lets that turn destroy a
        // released target instead of carrying it a whole frame longer.
        driver.frame_head_.clear();
        driver.recording_.clearFrameRecords();
        driver.frame_admissions_.clear();
        if (publishes_books) {
            driver.closeFrameBooks(before, driver.recording_.counters);
        }
        driver.owner_.finishFrame(token, submitted);
    }

    TargetTable::Claims& claims() noexcept
    {
        return driver.target_claims_;
    }
};

FrameDriver::FrameDriver(DeviceCore& owner_device) noexcept
  : owner_(owner_device)
  , recorder_(owner_device.caches, scratch_)
  , planner_(owner_device.caches)
{}

void FrameDriver::setDefaultContentProgram(vn::sptr<const vn::graphics::ShaderProgram> program)
{
    // THE VALUE, NOT THE OBJECT: what a frame records is the text that was current when the host announced it, so a
    // later edit of the program cannot change a frame that is already described.
    const std::lock_guard<std::mutex> program_held(program_mutex_);
    default_program_ = program != nullptr ? program->description() : vn::sptr<const vn::graphics::ShaderProgramDescription>{};
}

FrameDriver::CreateRefusal FrameDriver::create() noexcept
{
    if (owner_.device == VK_NULL_HANDLE) {
        return CreateRefusal::NoDevice;
    }
    if (command_pool_ == VK_NULL_HANDLE) {
        VkCommandPoolCreateInfo info{};
        info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        // A frame re-records ONE buffer, so the pool may reset it; the pool itself lives as long as this driver.
        info.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        info.queueFamilyIndex = owner_.queue_family;
        if (owner_.device_table.vkCreateCommandPool(owner_.device, &info, nullptr, &command_pool_) != VK_SUCCESS) {
            command_pool_ = VK_NULL_HANDLE;
            return CreateRefusal::CommandPool;
        }
    }
    if (completion_ == VK_NULL_HANDLE) {
        VkFenceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (owner_.device_table.vkCreateFence(owner_.device, &info, nullptr, &completion_) != VK_SUCCESS) {
            completion_ = VK_NULL_HANDLE;
            return CreateRefusal::Fence;
        }
    }
    // THE FRAME'S COMMAND BUFFER IS PART OF THIS MACHINERY, not of a frame: the pool carries
    // `VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT`, so beginning it per frame resets what the last one recorded.
    if (commands_ == VK_NULL_HANDLE) {
        VkCommandBufferAllocateInfo info{};
        info.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        info.commandPool        = command_pool_;
        info.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        info.commandBufferCount = 1U;
        if (owner_.device_table.vkAllocateCommandBuffers(owner_.device, &info, &commands_) != VK_SUCCESS) {
            commands_ = VK_NULL_HANDLE;
            return CreateRefusal::CommandBuffer;
        }
    }
    // THE DRIVER ID: the identity this driver keys its own tables by (see SubmissionTimeline). It is NOT completion
    // evidence - the device's watermark counts SUBMISSIONS, so a driver that stops framing stalls nothing.
    if (!driver_id_live_) {
        driver_id_      = owner_.addFrameDriver();
        driver_id_live_ = true;
    }
    return CreateRefusal::Ok;
}

bool FrameDriver::createScratch() noexcept
{
    if (!scratch_.create(owner_.device_table,
                         owner_.device,
                         owner_.allocator,
                         owner_.caches.uniformAlignment(),
                         owner_.caches.contentSetLayout(),
                         owner_.caches.drawSetLayout(),
                         owner_.caches.fullscreenSetLayout())) {
        return false;
    }
    // THE IMAGE CACHE MINTS THE BATCH ID (see ContentImages::openBatch): the driver holds the token while its scratch
    // exists, and drops it in destroyScratch() before the scratch goes.
    upload_batch_ = owner_.caches.openUploadBatch();
    // EVERY DRIVER OWNS ITS OWN TIMESTAMP QUERY POOL: a borrowed driver comes up here, after the device has learned
    // whether its queue family can write timestamps, so its frames answer the FrameTiming the advertised GpuTimings
    // feature promises instead of staying disengaged for the session's life.
    if (queueWritesTimestamps(owner_.timestamp_valid_bits, owner_.timestamp_period)) {
        (void)ensureTimestampQueries(2U);
    }
    return true;
}

void FrameDriver::destroyScratch() noexcept
{
    // THE BATCH CLOSES BEFORE THE SCRATCH IT BELONGS TO: no batch book survives a destroyed driver, and the id is
    // never reused.
    if (upload_batch_ != 0U) {
        owner_.caches.closeUploadBatch(upload_batch_);
        upload_batch_ = 0U;
    }
    scratch_.destroy();
}

void FrameDriver::destroy() noexcept
{
    // AN UNFINISHED FRAME'S CLAIMS MUST NOT OUTLIVE THE TABLES THEY NAME: clearing here is idempotent when every frame
    // path already ran its guard, and keeps a driver destroyed between frames from parking a stale ticket.
    frame_admissions_.clear();
    // THE SCRATCH GOES FIRST of this driver's objects: its descriptor pool holds the cached sets, and the device's
    // layouts (which the sets were allocated against) outlive it - `DeviceCore` destroys the scratch before the
    // caches, and this call is idempotent for the paths that reach a destroy without a shutdown.
    destroyScratch();
    // THE IDENTITY LEAVES FIRST: a submission timeline that still lists this driver lets it key a table nothing will read
    // again; the completion watermark never consulted it, so nothing about released objects changes here.
    if (driver_id_live_) {
        owner_.removeFrameDriver(driver_id_);
        driver_id_live_ = false;
    }
    if (owner_.device != VK_NULL_HANDLE) {
        if (completion_ != VK_NULL_HANDLE) {
            owner_.device_table.vkDestroyFence(owner_.device, completion_, nullptr);
            completion_ = VK_NULL_HANDLE;
        }
        if (command_pool_ != VK_NULL_HANDLE) {
            // THE BUFFER GOES WITH ITS POOL: freeing it first keeps the two handles in step when only one of them
            // exists (a create that failed after the pool), and the pool's own destruction would free it anyway.
            if (commands_ != VK_NULL_HANDLE) {
                owner_.device_table.vkFreeCommandBuffers(owner_.device, command_pool_, 1U, &commands_);
                commands_ = VK_NULL_HANDLE;
            }
            owner_.device_table.vkDestroyCommandPool(owner_.device, command_pool_, nullptr);
            command_pool_ = VK_NULL_HANDLE;
        }
        if (timestamp_pool_ != VK_NULL_HANDLE) {
            owner_.device_table.vkDestroyQueryPool(owner_.device, timestamp_pool_, nullptr);
            timestamp_pool_ = VK_NULL_HANDLE;
        }
    }
    timestamps_        = false;
    timestamp_queries_ = 0U;
    clock_frames_      = 0U;
    books_             = FrameBooks{};
    {
        // THE ANSWER GOES WITH THE SESSION: a report read after this driver is destroyed must not describe a frame
        // whose objects no longer exist.
        const std::lock_guard<std::mutex> held(books_mutex_);
        answered_books_ = FrameBooks{};
    }
    default_program_ = nullptr;
}

bool FrameDriver::ensureTimestampQueries(const std::uint32_t needed) noexcept
{
    if (timestamp_pool_ != VK_NULL_HANDLE && timestamp_queries_ >= needed) {
        return true;
    }
    if (timestamp_pool_ != VK_NULL_HANDLE) {
        owner_.device_table.vkDestroyQueryPool(owner_.device, timestamp_pool_, nullptr);
        timestamp_pool_    = VK_NULL_HANDLE;
        timestamp_queries_ = 0U;
    }
    VkQueryPoolCreateInfo info{};
    info.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType  = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = needed;
    if (owner_.device_table.vkCreateQueryPool(owner_.device, &info, nullptr, &timestamp_pool_) != VK_SUCCESS) {
        timestamp_pool_    = VK_NULL_HANDLE;
        timestamp_queries_ = 0U;
        return false;
    }
    timestamp_queries_ = needed;
    timestamps_        = true;
    return true;
}

std::uint64_t FrameDriver::frameHeadStorageGrows() const noexcept
{
    return frame_head_.storageGrows();
}

RecordingNumbers FrameDriver::recordingNumbers() const noexcept
{
    RecordingNumbers numbers;
    numbers.barrier_dependencies = barrier_tally_.dependencies;
    numbers.barriers             = barrier_tally_.barriers;
    numbers.state_commands       = recorder_.stateCommands();
    numbers.buffer_binds         = recorder_.bufferBinds();
    numbers.material_packs       = recorder_.materialPacks();
    numbers.content_set_reuses   = recorder_.contentSetReuses();
    numbers.program_resolutions  = planner_.programResolutions();
    numbers.pipeline_resolutions = planner_.pipelineResolutions();
    numbers.debug_labels         = debug_labels_;
    return numbers;
}

FrameDriver::ScratchNumbers FrameDriver::scratchNumbers() const noexcept
{
    return ScratchNumbers{ scratch_.ringBuilds(), scratch_.setBuilds(), scratch_.setsLive() };
}

void FrameDriver::closeFrameBooks(const ContentTotals& before, const vn::graphics::FrameCounters& counters) noexcept
{
    const ContentTotals after = owner_.contentNumbers();
    books_.counters            = counters;
    // `stream_releases` / `texture_releases` stay 0 for a frame: this device only lets go when a host says so, which
    // happens BETWEEN frames - and an explicit release is an announcement, not a frame's own number (see
    // FrameUploads). A texture a new revision replaced is a BUILD (it never stopped being resident).
    vn::graphics::FrameUploads frame_uploads;
    frame_uploads.stream_uploads  = after.stream_builds - before.stream_builds;
    frame_uploads.stream_bytes    = after.stream_bytes - before.stream_bytes;
    frame_uploads.texture_uploads = after.texture_builds - before.texture_builds;
    frame_uploads.texture_bytes   = after.texture_bytes - before.texture_bytes;
    books_.uploads                 = frame_uploads;
    // WHAT THE FRAME SPENT ON THE CACHE LOCK, as the same kind of delta (see FrameLocking): the head's one hold plus
    // anything a host verb slipped in while this frame ran - a steady frame is a CONSTANT here, whatever it draws.
    vn::graphics::FrameLocking locking;
    locking.acquisitions = after.cache_lock_acquisitions - before.cache_lock_acquisitions;
    locking.waits        = after.cache_lock_waits - before.cache_lock_waits;
    books_.locking        = locking;
    // THE FRAME IS ANSWERED (see answered_books): everything it measured - the counters, this frame's uploads, the lock's
    // cost, and the device time its fence wait made readable - becomes the value a host reads, in ONE copy under the
    // lock. After this point the frame thread touches `books_` no more, which is what makes the answer a closed value
    // rather than a table someone may still be filling.
    {
        const std::lock_guard<std::mutex> held(books_mutex_);
        answered_books_ = books_;
    }
}

WindowTarget* FrameDriver::resolvePresenter(PresentTarget* const present_to) const noexcept
{
    return owner_.windows.presenter(present_to);
}

void FrameDriver::reportClaimConflict(const RenderTarget* const target, FrameRecording& recording, const char8_t* const sentence)
{
    if (claim_conflicts_.insert(target).second) {
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, u8"vk.target.claim_conflict", sentence));
    }
    recording.claim_refused = true;
    recording.refused_pass  = true;
}

bool FrameDriver::claimSampled(TargetTable::Claims& claims, FrameRecording& recording, const RenderTarget* const sampled)
{
    // A PASS THAT SAMPLES A TARGET READS ITS IMAGES, and a target's "sampled vs attachment" layout is per-frame state:
    // the sampler takes the same claim the drawer does (R5's other half). A conflict skips THIS pass and says so once
    // per (target, episode), exactly like a drawing conflict - and it says the same sentence for a frame and a
    // preparation, because the repair is the same and the code names which fact it was.
    if (sampled == nullptr || claims.claim(sampled)) {
        return true;
    }
    reportClaimConflict(sampled,
                        recording,
                        u8"vk: a pass samples a target another frame driver is drawing into right now; the pass was skipped - drive "
                        u8"the other engine on another target, or wait for its frame to finish");
    return false;
}

bool FrameDriver::claimPassSamples(TargetTable::Claims& claims, FrameRecording& recording, const PassDraw& draw, const FrameDescription::Pass& entry)
{
    bool every = true;
    for (const DrawPacket& description : draw.packets) {
        if (description.kind == vn::graphics::DrawKind::Fullscreen && !claimSampled(claims, recording, description.source)) {
            every = false;
        }
    }
    for (const ImageSource& input : entry.inputs) {
        if (!claimSampled(claims, recording, input.target)) {
            every = false;
        }
    }
    return every;
}

void FrameDriver::reportContentRefusal(const ContentRefusal& refusal)
{
    recording_.content_refused = true;
    if (content_report_.shouldReport()) {
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning, refusal.category(), refusal.code(), refusal.message()));
    }
}

void FrameDriver::reportWindowState(const WindowTarget& target)
{
    // THE WINDOW'S OWN SENTENCE, in ONE place (see WindowTarget::presentationState): the three states mean three
    // different things with three different repairs, so the report names which one stopped the pass instead of accusing
    // the host of a presenter it never named.
    const WindowTarget::PresentationState state = target.presentationState();
    owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                  DiagnosticCategory::UnsupportedRequest,
                                  u8"vk.window.not_ready",
                                  state == WindowTarget::PresentationState::Detached
                                      ? vn::String(u8"vk: a window pass names this device's presenter, but the window is detached (its host window "
                                                   u8"is gone, or the move to a new handle could not be rebuilt); the pass was left out")
                                      : state == WindowTarget::PresentationState::NotAttached
                                          ? vn::String(u8"vk: a window pass names this device's presenter, but it was never attached to this device "
                                                       u8"(or its attach was refused); the pass was left out")
                                          : vn::String(u8"vk: a window pass names this device's presenter, but it has no live swapchain - the last "
                                                       u8"(re)build produced none, and its own refusal was reported when it happened; the pass was "
                                                       u8"left out")));
}

void FrameDriver::markLaterWriters(FrameHead& head) noexcept
{
    // THE FRAME'S LAST WRITER OF EACH TARGET (see `resolvesSampleBuffers`). A multisampled target's sample
    // buffers are resolved by the LAST pass that writes it: every earlier pass stores them and the next one loads them,
    // so only the tail's store may be dropped - and the tail is what resolves them into the picture. The fact belongs to
    // the compiled frame (the order plus the target each pass writes), and it is taken from the CLAIMED passes: a pass
    // this walk refused never runs, so the request's order alone would name a writer that does not exist.
    const std::span<FrameHead::Pass> claimed = head.passes();
    for (std::size_t index = 0; index < claimed.size(); ++index) {
        if (claimed[index].draw->target == nullptr) {
            continue; // a window pass: the acquired image is never multisampled and never resolves
        }
        for (std::size_t later = index + 1U; later < claimed.size(); ++later) {
            if (claimed[later].draw->target == claimed[index].draw->target) {
                claimed[index].target.markLaterWriter();
                break;
            }
        }
    }
}

FrameDriver::PassClaim FrameDriver::claimWindowPass(const PassDraw& draw,
                                                    const FrameDescription::Pass& entry,
                                                    const PassMode mode,
                                                    TargetTable::Claims& claims,
                                                    FrameHead& head,
                                                    FrameRecording& recording) noexcept
{
    // ONE QUESTION, THREE ANSWERS (`G4`): "no presenter this device handed out", "the presenter has no
    // live swapchain" and "the presenter is fine" used to be two answers, and the second was reported as the first - so
    // a host whose own window lost its chain was told it had passed a foreign presenter.
    if (recording.window == nullptr) {
        if (owner_.windows.reports().window[DeviceWindows::Reports::Window::Presenter].shouldReport()) {
            owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                          DiagnosticCategory::UnsupportedRequest,
                                          u8"vk.window.presenter_missing",
                                          u8"vk: a window pass names no presenter this device handed out; it was left out"));
        }
        recording.refused_pass = true;
        return PassClaim::Skipped;
    }
    // THE WALK ASKS THE QUESTION ITS MODE NEEDS, AND NEITHER ONE IS "DOES A CHAIN EXIST?" (`G1`).
    // `ready()` answers whether a chain exists RIGHT NOW, and this backend's rebuild destroys the old chain before it
    // builds the new one - so a rebuild that failed (a zero extent, a refused `vkCreateSwapchainKHR`, a refused
    // depth-image allocation) leaves an attached target with no chain. Asked as a guard here, that fact ended the
    // window for the session: the only call that could repair it - the acquire that rebuilds - never ran.
    //   - A RECORDED FRAME needs an IMAGE, and `acquire` is the verb that gets one, including building the chain the
    //     target owes: it is asked once per frame, AFTER the pass' sampled-target claims so a skipped pass takes no
    //     image it would never draw into.
    //   - A WARM-UP acquires nothing (`P11`), so it asks the chain: preparing a pass against one that does not exist
    //     has nothing to prepare.
    if (mode != PassMode::Record && !recording.window->ready()) {
        if (owner_.windows.reports().window[DeviceWindows::Reports::Window::NotReady].shouldReport()) {
            reportWindowState(*recording.window);
        }
        recording.refused_pass = true;
        return PassClaim::Skipped;
    }
    // THE SAMPLES ARE CLAIMED BEFORE THE ACQUIRE: a pass that loses a sampled-target claim is skipped
    // without taking a surface image it would never draw into, so an otherwise-claimed frame cannot present an
    // unrendered image it acquired only for this refused pass.
    if (!claimPassSamples(claims, recording, draw, entry)) {
        return PassClaim::Skipped;
    }
    if (mode == PassMode::Record && !recording.window_acquired && !recording.window_refused) {
        vn::String why;
        if (!recording.window->acquire(&why)) {
            if (recording.window->deviceLost()) {
                // The frame is over: nothing can run on a lost device, so the walk stops here instead of letting every
                // later pass build against it. The sentence is reported once (see noteDeviceLost), and Lost is the
                // outcome the host acts on.
                (void)owner_.noteDeviceLost(VK_ERROR_DEVICE_LOST, "vkAcquireNextImageKHR");
                return PassClaim::DeviceLost;
            }
            const WindowTarget::PresentationState state = recording.window->presentationState();
            if (state == WindowTarget::PresentationState::Detached || state == WindowTarget::PresentationState::NotAttached) {
                // THE WINDOW IS NOT A PLACE TO PRESENT: its own state is the answer, and the acquire's sentence would
                // only repeat it.
                if (owner_.windows.reports().window[DeviceWindows::Reports::Window::NotReady].shouldReport()) {
                    reportWindowState(*recording.window);
                }
            }
            else if (owner_.windows.reports().window[DeviceWindows::Reports::Window::Acquire].shouldReport()) {
                // AN IMAGE THIS FRAME COULD NOT HAVE, with the cause the target itself reported: a chain that exists
                // but handed none out (a timeout, a surface error), or a rebuild that failed and named the allocation it
                // was refused.
                owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.window.acquire_failed",
                                              why.empty() ? vn::String(u8"vk: the window's next image could not be acquired") : std::move(why)));
            }
            recording.window_refused = true;
            recording.refused_pass   = true;
            return PassClaim::Skipped;
        }
        owner_.windows.reports().window[DeviceWindows::Reports::Window::Acquire].rearm(); // the image arrived: this episode is over
        // THE PROMISE AND THE HOLD, TWO FACTS (see FrameRecording::picture_owed): taking the image commits this frame
        // to a present, and that answer survives the give-back every failure path below performs.
        recording.window_acquired = true;
        recording.picture_owed    = true;
    }
    if (mode == PassMode::Record && !recording.window_acquired) {
        // A LATER WINDOW PASS IN A FRAME WHOSE ACQUIRE ALREADY FAILED: the refusal was reported once, and there is
        // still no image to draw into.
        recording.refused_pass = true;
        return PassClaim::Skipped;
    }
    // THIS PASS FOUND A PRESENTER IT CAN DRAW INTO AND ITS SAMPLES ARE CLAIMED: the two episodes that name the ways
    // presentation could not happen are over (see ReportOnce - a condition is re-armed where it ends, not at shutdown).
    owner_.windows.reports().window[DeviceWindows::Reports::Window::Presenter].rearm();
    owner_.windows.reports().window[DeviceWindows::Reports::Window::NotReady].rearm();
    FrameHead::Pass& pass_head = head.beginPass(draw.packets.size());
    pass_head.entry            = &entry;
    pass_head.draw             = &draw;
    pass_head.target           = PassTarget::forWindow(*recording.window);
    return PassClaim::Claimed;
}

FrameDriver::PassClaim FrameDriver::claimTargetPass(const PassDraw& draw,
                                                    const FrameDescription::Pass& entry,
                                                    TargetTable::Claims& claims,
                                                    FrameHead& head,
                                                    FrameRecording& recording) noexcept
{
    // ONE DRIVER AT A TIME, ONE FRAME AT A TIME (see TargetTable): the claim is taken BEFORE the attachments are built,
    // because rebuilding a target is the claim holder's verb (`R5`). A lost claim skips THIS pass - the rest of the
    // frame still runs (`G7`) - and says so once per (target, episode).
    if (!claims.claim(draw.target)) {
        reportClaimConflict(draw.target,
                            recording,
                            u8"vk: a pass named a target another frame driver is drawing into right now; the pass was skipped - drive the "
                            u8"other engine on another target, or wait for its frame to finish");
        return PassClaim::Skipped;
    }
    if (!claimPassSamples(claims, recording, draw, entry)) {
        return PassClaim::Skipped;
    }
    // THE DEPTH THIS PASS ATTACHES MAY BELONG TO ANOTHER TARGET (RenderTarget::shareDepth). Claiming only the borrower
    // would let two drivers write ONE image - the lender's depth - with two submissions at once, and would let both
    // write that image's ONE layout record from two threads. The borrow edge is therefore a claim on the LENDER, and a
    // contended lender skips this pass exactly like a contended target (`G10`). A WARM-UP TAKES THE SAME CLAIMS: a
    // build that reads a lender's view without holding the lender is exactly the drift this one walker exists to
    // prevent.
    if (const vn::rptr<RenderTarget> lender = draw.target->depthSource(); lender != nullptr && !claims.claim(lender)) {
        reportClaimConflict(lender,
                            recording,
                            u8"vk: a pass draws against a depth another frame driver is drawing into right now; the pass was skipped - drive "
                            u8"the other engine on another target, or wait for its frame to finish");
        return PassClaim::Skipped;
    }
    // ONE CALL, ONE ANSWER, AND THE HANDLE KEEPS IT (see TargetTable::ensure and PassTarget::forTarget): the record the
    // build left behind is what this pass draws into, and the handle shares ownership of it, so a release announced
    // while the frame records - which does not wait for it (R6) - can park that record but cannot take it away from a
    // frame that has already resolved it. A borrowed depth's lender is held the same way for this pass.
    std::shared_ptr<TargetObjects> lender_hold;
    std::shared_ptr<TargetObjects> claimed_record = owner_.target_table.ensure(*draw.target, &lender_hold);
    if (claimed_record == nullptr) {
        recording.refused_pass = true;
        return PassClaim::Skipped;
    }
    FrameHead::Pass& pass_head = head.beginPass(draw.packets.size());
    pass_head.entry            = &entry;
    pass_head.draw             = &draw;
    pass_head.target           = PassTarget::forTarget(std::move(claimed_record), std::move(lender_hold));
    return PassClaim::Claimed;
}

FrameDriver::PassWalk FrameDriver::claimPasses(const FrameDescription& frame,
                                               WindowTarget* const     window,
                                               const PassMode          mode,
                                               TargetTable::Claims&    claims,
                                               FrameHead&              head,
                                               FrameRecording&         recording) noexcept
{
    // WHERE A PASS THAT NAMES NO TARGET DRAWS: the acquired image of the presenter the frame named (see
    // resolvePresenter). A pass that samples a target takes a claim on it below, exactly like a pass that draws into one.
    recording.window = window;

    for (const FrameDescription::Pass& entry : frame.passes) {
        if (entry.pass == nullptr) {
            continue; // the SDK's rule: an entry that names no pass is nothing to run (see RenderFrameExecutor)
        }
        if (!entry.draw.has_value()) {
            continue; // a pass that issued nothing: the scope opens and closes, nothing to record
        }
        const PassDraw& draw = *entry.draw;
        if (!vn::graphics::passHasEffect(draw)) {
            continue; // neither a draw packet nor an announced clear: NOT A SCOPE (see FrameCounts / passHasEffect)
        }

        // WHAT THE FRAME'S SHAPE RECORDS (see FrameCounters): a scope enters the plan when it has an effect - it drew
        // something, or it announced a clear (a clear is the pass' own load-op, so a clear-only pass is a real pass
        // with no draws). The rule is the SDK's shape definition (`passHasEffect`), so every backend counts the same;
        // ONLY A RECORDED FRAME COUNTS, because a warm-up reports the shape it read from the frame itself.
        std::uint64_t packets = 0U;
        std::uint64_t draws   = 0U;
        for (const DrawPacket& description : draw.packets) {
            packets += vn::graphics::packetDraws(description) ? 1U : 0U;
            draws += vn::graphics::drawItemsOf(description);
        }
        const auto count_pass = [&recording, mode, packets, draws]() {
            if (mode != PassMode::Record) {
                return;
            }
            ++recording.counters.passes;
            recording.counters.draw_packets += packets;
            recording.counters.draws += draws;
        };

        // ONE WALKER FOR BOTH FRAME VERBS, SPLIT BY TARGET KIND: claimWindowPass owns the presenter rules, the acquire
        // and the window reports; claimTargetPass owns the target, sampled-target, lender and build claims.
        const PassClaim claim = draw.target == nullptr ? claimWindowPass(draw, entry, mode, claims, head, recording)
                                                       : claimTargetPass(draw, entry, claims, head, recording);
        if (claim == PassClaim::DeviceLost) {
            return PassWalk::DeviceLost;
        }
        if (claim == PassClaim::Claimed) {
            count_pass();
        }
    }

    markLaterWriters(head);

    // THE FRAME'S READ SET IS RESOLVED WITH ITS WRITE SET: which record each full-screen packet samples
    // and which record a pass' shadow comes from are values the frame OWNS from the claim on - so a release announced
    // while the frame records parks the record instead of taking the picture away, and the record loop takes no
    // target-map lock (see resolveReadSet).
    resolveReadSet(head, recording);

    if (head.passes().empty()) {
        // A WALK THAT TOOK THE WINDOW'S IMAGE RETURNS IT (see FrameRecording::giveBackWindowImage): an acquire is a
        // pair with a present, and no pass was claimed to present it. The PROMISE is withdrawn with it - the walk took
        // the image before it knew it could draw nothing into it, and no picture was ever recorded - so the frame
        // answers `Skipped` and not the `Lost` a failure earns: a swapchain rebuild cannot fix a refused pass, and
        // asking for one per frame would buy a device wait for a content defect.
        recording.giveBackWindowImage();
        recording.picture_owed = false;
        return PassWalk::Nothing;
    }
    return PassWalk::Ready;
}

void FrameDriver::resolveReadSet(FrameHead& head, FrameRecording& recording) noexcept
{
    // THE DEPTHS THIS FRAME LENDS, collected once: every target another pass' target borrows its depth from
    // (RenderTarget::shareDepth resolves to one pointer per borrower, and the borrower was built by the walk above).
    // `resolveShadowSource` skips them - an image cannot be a shader's picture and a pass' depth attachment in the same
    // frame - and collecting them HERE is what lets every pass' shadow be resolved before the record loop opens.
    for (const FrameHead::Pass& item : head.passes()) {
        if (item.draw->target != nullptr) {
            if (const vn::rptr<RenderTarget> lender = item.draw->target->depthSource(); lender != nullptr) {
                recording.lent_depths.push_back(lender);
            }
        }
    }
    for (FrameHead::Pass& pass_head : head.passes()) {
        const PassDraw& draw = *pass_head.draw;
        for (std::size_t index = 0; index < draw.packets.size(); ++index) {
            const DrawPacket& description = draw.packets[index];
            if (description.kind != vn::graphics::DrawKind::Fullscreen || description.source == nullptr) {
                continue;
            }
            // THE SOURCE'S RECORD, RESOLVED ONCE: the draw was claimed by the walk, so what is left is the record the
            // recorder binds - and the pass slot now keeps it (a release parks it rather than emptying the frame's
            // answer). An unbuilt source stays null and the recorder reports its own refusal, with its own code.
            const std::shared_ptr<TargetObjects> source = owner_.target_table.lookup(description.source);
            if (source == nullptr || !source->built()) {
                continue;
            }
            pass_head.sources[index] = source;
        }
        if (pass_head.entry != nullptr) {
            (void)owner_.resolveShadowSource(pass_head.entry->inputs, recording.lent_depths, pass_head.shadow_map, pass_head.shadow);
        }
    }
}

void FrameDriver::resolveFrameHead(FrameHead& head, FrameAdmissions& frame_admissions) noexcept
{
    // EVERY CACHE CONSULTATION HAPPENS HERE: one hold of the cache's lock answers what this frame draws with -
    // programs, streams, pipelines and every texture
    // upload - and the recording uses only those values (see ContentLock::Lock). A release another thread announces
    // while this frame records therefore cannot change what the frame already resolved, and the recording path takes no
    // lock at all (S6c; T3).
    const ContentLock::Lock cache_lock = owner_.caches.lock();
    // THE RESOLUTION CONTEXT IS ONE VALUE FOR EVERY VERB THIS HEAD RUNS (see ContentPlanner::ResolveContext): the
    // same lock proof, command buffer, upload batch, admissions book and tally reach planCommand / planFullscreen /
    // resolveTextures / resolveImports, so no call can pair one frame's command buffer with another's batch.
    const ContentPlanner::ResolveContext resolve_context{ cache_lock, commands_, uploadBatch(), frame_admissions, &barrier_tally_ };
    // THE DEFAULT PROGRAM IS A VALUE FOR THIS RESOLUTION (see program_mutex): a host may announce another one while
    // this runs, and a head that read the field twice could compile two variants of one answer.
    vn::sptr<const vn::graphics::ShaderProgramDescription> head_program;
    {
        const std::lock_guard<std::mutex> program_held(program_mutex_);
        head_program = default_program_;
    }
    for (FrameHead::Pass& pass_head : head.passes()) {
        const PassDraw& pass_draw = *pass_head.draw;
        for (std::size_t packet_index = 0; packet_index < pass_draw.packets.size(); ++packet_index) {
            const DrawPacket&  description = pass_draw.packets[packet_index];
            FrameHead::Packet& packet      = pass_head.packets()[packet_index];
            if (!description.view.camera.present) {
                continue; // no camera means the recorder issues nothing; do not compile or upload it
            }
            if (description.kind == vn::graphics::DrawKind::Fullscreen) {
                FrameHead::DrawPlan& plan = head.beginPlans(packet, 1U).front();
                if (!planner_.planFullscreen(description, pass_draw, pass_head.target.compatibility(), head, plan, packet.refusal, resolve_context)) {
                    continue; // a refused recipe names no draw: do not resolve frame stand-ins or upload its imports
                }
                // The destination's stand-in, its sampler and the shadow sampler are frame facts; a full-screen draw
                // samples the target it names (assembled where the source is), not a material's slots.
                planner_.resolveFrameTextures(head, packet.refusal, resolve_context);
                // AND THE PASS' DECLARED IMPORTS: the textures its input list names are uploaded here (a copy may not be
                // recorded inside a rendering instance) and resolved into `plan.imports`; the recorder places them
                // after the source's picture set. The source record is already claimed for this frame, so the head can
                // bound the uploads to the bindings that picture set leaves free - and skip them entirely when the
                // source is absent or too wide, because that recorder will refuse the draw before binding anything.
                if (pass_head.entry != nullptr) {
                    const std::shared_ptr<TargetObjects>& source_record = pass_head.sources[packet_index];
                    if (source_record != nullptr && source_record->built()) {
                        const ContentDraw::FullscreenSource source = ContentDraw::FullscreenSource::fromTarget(*source_record);
                        if (source.views.size() <= detail::kFullscreenSamplerBindings) {
                            const std::size_t used = source.views.size() + (source.depth_view != VK_NULL_HANDLE ? 1U : 0U);
                            const auto        slot_capacity = static_cast<std::uint32_t>(detail::kFullscreenSamplerBindings - used);
                            planner_.resolveImports(pass_head.entry->inputs, slot_capacity, head, plan, packet.refusal, resolve_context);
                        }
                    }
                }
                continue;
            }
            if (description.commands == nullptr) {
                continue;
            }
            const std::span<FrameHead::DrawPlan> plans = head.beginPlans(packet, description.commands->size());
            for (std::size_t command_index = 0; command_index < description.commands->size(); ++command_index) {
                FrameHead::DrawPlan& plan = plans[command_index];
                if (!planner_.planCommand((*description.commands)[command_index],
                                          pass_draw,
                                          head_program,
                                          pass_head.target.compatibility(),
                                          head,
                                          plan,
                                          packet.refusal,
                                          resolve_context))
                {
                    continue; // the plan stays empty and `record` skips exactly this command
                }
            }
        }
    }
}

PresentOutcome FrameDriver::executeFrame(const FrameDescription& frame, PresentTarget* present_to)
{
    // ONE FRAME AT A TIME PER DRIVER, AS A CHECKED FACT (see FrameGate): another thread waits here, and a frame started
    // from the thread that is ALREADY driving one is refused - a re-entrant frame would corrupt this driver's command
    // buffer and fence silently. The gate is the DRIVER's, so a second driver is not serialised against this one for
    // free. The lease releases the gate on EVERY return below, which is why it is a lease and not a pair of calls.
    const FrameGate::Exclusive frame_lease = frames_.enterExclusive();
    if (!frame_lease) {
        reportReentry(u8"vk: a frame was started from the thread that is already driving one (a hook or a sink drove "
                      u8"another engine); this frame was refused - one driver drives one frame at a time, so drive the "
                      u8"second engine from another thread or after waitForFrame");
        return PresentOutcome::Refused;
    }

    // FRAME BODIES OVERLAP (see DeviceCore::body_gate): an OFF-SCREEN frame takes the gate SHARED, so another driver's
    // frame may record and submit at the same time - everything a frame touches is either its own (scratch, command
    // pool, fence) or under its own lock (the caches, the allocator, the target map). A frame that PRESENTS is the
    // exception: the swapchain, its semaphores and the window's report episodes are one device resource, so a window
    // frame takes the gate EXCLUSIVELY and is serialised with every other frame.
    //
    // AND A BODY ENTERED FROM INSIDE ONE IS REFUSED, NOT QUEUED (see FrameGate): a hook driving another engine of this
    // device runs on this thread, which already holds the gate - waiting there would be the thread waiting for itself.
    std::optional<FrameGate::Shared>    offscreen_body;
    std::optional<FrameGate::Exclusive> window_body;
    if (present_to != nullptr) {
        window_body.emplace(owner_.body_gate.enterExclusive());
    }
    else {
        offscreen_body.emplace(owner_.body_gate.enterShared());
    }
    const bool body_entered = present_to != nullptr ? static_cast<bool>(*window_body) : static_cast<bool>(*offscreen_body);
    if (!body_entered) {
        reportReentry(u8"vk: a frame was started from a thread that is already inside a frame of this device (a hook or "
                      u8"a sink drove another engine); this frame was refused - a thread drives one frame at a time");
        return PresentOutcome::Refused;
    }

    // THE WINDOW A `Probe` DEVICE OWNS IS PUMPED AT THE PRESENTING FRAME'S START (see the class note): the module
    // starts no thread and no loop, so the party that owns the window delivers what the platform queued - and only a
    // frame that presents has a reason to. A close request is acted on there, after the platform's dispatch returned.
    if (present_to != nullptr) {
        owner_.windows.pump();
    }

    if (!(owner_.device != VK_NULL_HANDLE && !owner_.device_lost)) {
        if (owner_.device_lost) {
            // The one loss report already said why and what to do (see noteDeviceLost): a frame asked after it is
            // skipped without touching the device, not re-explained per frame. A frame that expected a window still
            // says its picture did not arrive - Lost is the outcome a host acts on.
            return present_to != nullptr ? PresentOutcome::Lost : PresentOutcome::Skipped;
        }
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::SubmissionFailed,
                                      u8"vk.session.not_initialized",
                                      u8"vk: a frame was handed to a device that is not up"));
        return PresentOutcome::Skipped;
    }

    // THE FRAME'S BOOKS OPEN HERE AND CLOSE ON EVERY EXIT (see FrameRun above): the report always describes the frame
    // that just ended - an empty one included - and the upload numbers are this frame's own delta. The warm-up opens
    // the same run with `publishes_books == false`, so the two verbs share one open/release order.
    FrameRun run{ *this, frame, true };
    switch (claimPasses(frame, resolvePresenter(present_to), PassMode::Record, run.claims(), frame_head_, recording_)) {
    case PassWalk::DeviceLost:
        // The one loss report already said why (see noteDeviceLost): nothing can run on a lost device.
        return PresentOutcome::Lost;
    case PassWalk::Nothing:
        if (!recording_.refused_pass && no_targets_report_.shouldReport()) {
            owner_.report(deviceDiagnostic(DiagnosticSeverity::Info,
                                          DiagnosticCategory::UnsupportedRequest,
                                          contentRefusalCode(ContentRefusalCause::NoRunnablePass),
                                          u8"vk: the frame had no pass this backend can run (off-screen targets and host windows are "
                                          u8"served); nothing was submitted"));
        }
        // THE WALK RETURNED THE WINDOW'S IMAGE AND WITHDREW THE PROMISE (see claimPasses): a frame that claims no pass
        // has nothing to present, so the answer is `Skipped` - and it is read from the promise like every other
        // frame-level answer after the acquire, so the two cannot disagree.
        return recording_.unrunOutcome();
    case PassWalk::Ready: break;
    }
    no_targets_report_.rearm(); // a pass ran: the "nothing I can run" episode is over
    if (!recording_.claim_refused) {
        claim_conflicts_.clear(); // no pass lost its target this frame: the conflict episode is over
    }

    if (!recordFrame()) {
        return recording_.unrunOutcome();
    }
    const bool completed = submitFrame(run);
    return presentFrame(completed);
}

bool FrameDriver::recordFrame()
{
    // ONE COMMAND BUFFER, ONE FENCE, ONE WAIT. The buffer is THIS DRIVER'S (see create): beginning it resets what the
    // last frame recorded, so a frame pays no allocate/free pair and has no "could not get a buffer" branch - the
    // object either exists (the device came up) or this device was never initialized. The frame is submitted and
    // finished before the call returns, which is what makes "read the pixels right after" mean what it says.
    //
    // AND A FRAME THAT STOPS HERE STILL OWES ITS ANSWER (see FrameRecording::unrunOutcome): it took the surface's
    // image, so the picture did not arrive and the host is told `Lost` - the give-back returns the IMAGE, never the
    // promise. The same two lines close the end-of-buffer and submission failures below; `Skipped` is left to a frame
    // with no surface, and to the walk above that claimed no pass.
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (owner_.device_table.vkBeginCommandBuffer(commands_, &begin) != VK_SUCCESS) {
        owner_.report(
            deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::SubmissionFailed, u8"vk.frame.begin_failed", u8"vk: vkBeginCommandBuffer failed"));
        recording_.giveBackWindowImage();
        return false;
    }

    // A FRAME AND EVERY PASS IN IT ARE NAMED TO A CAPTURE TOOL (see Device::debugMarkers and DeviceCore::beginLabel):
    // without labels a RenderDoc/NSight frame is one anonymous command stream, and every name needed is already here
    // (the frame's own pass names). The frame's region opens here, so the head's texture uploads are inside it too.
    constexpr float kFrameLabelColor[4]{ 0.28F, 0.47F, 0.86F, 1.0F };
    recording_.frame_labelled = owner_.beginLabel(commands_, u8"vk frame", kFrameLabelColor);
    if (recording_.frame_labelled) {
        ++debug_labels_;
    }

    // THE DEVICE CLOCK OPENS HERE (see FrameTiming): the reset is legal outside a rendering instance, which is where this
    // is, and the pair is closed before the buffer ends below. SAMPLED, not every frame (see kTimestampSampleFrames).
    ++clock_frames_;
    const bool sample_clock        = timestamps_ && (clock_frames_ % kTimestampSampleFrames) == 1U;
    // ONE QUERY PER PASS BOUNDARY, beside the frame's own pair (see PassTiming): a boundary is the END of a pass and it
    // is written at `ALL_COMMANDS`, because a timestamp answers "when did everything before it finish" - a boundary that
    // does not wait (the 1.0 `TOP_OF_PIPE` habit) measures when the command processor ARRIVED, which is not what a pass
    // spent. A frame that needs more than the pool holds recreates it here, which is legal because no command buffer is
    // in flight; a device that cannot grow it keeps the frame's own timestamps and answers no attribution.
    const std::uint32_t pass_count = static_cast<std::uint32_t>(frame_head_.passes().size());
    recording_.query_count          = 2U + pass_count;
    recording_.per_pass_clock       = sample_clock && ensureTimestampQueries(recording_.query_count);
    if (recording_.per_pass_clock) {
        owner_.device_table.vkCmdResetQueryPool(commands_, timestamp_pool_, 0U, recording_.query_count);
        // THE FRAME'S START takes no wait (every earlier command of this buffer is about to be recorded), which is what
        // `TOP_OF_PIPE` means for a timestamp - `NONE` would be the same statement spelled for a barrier.
        owner_.device_table.vkCmdWriteTimestamp2(commands_, kFrameClockStartStage, timestamp_pool_, 0U);
    }

    // THE HEAD RESOLVES EVERY PLAN AND RECORDS EVERY UPLOAD (see resolveFrameHead): one hold of the cache lock, and the
    // recording below uses only the values it produced - so it takes no lock and names no cache entry. This runs
    // BEFORE the ring is sized because the resolved plans are what say which material keys and content draws this
    // frame will actually record; the cache lock is released before beginFrame can grow the ring.
    resolveFrameHead(frame_head_, frame_admissions_);

    // THE RING'S CURSOR RESTARTS HERE; THE SET CACHE DOES NOT (see FrameScratch::beginFrame): the previous frame's
    // submission is complete by now (the device submits synchronously), but a CACHED descriptor set has to outlive the
    // frame that built it - the pool is never reset, entries are freed one at a time and swept after many frames
    // (`N1`). What restarts is the uniform ring's write cursor, not the pool.
    // THE FRAME'S SLICE COUNTS ARE KNOWN BEFORE ANYTHING RECORDS: one PACKET slice per DrawPacket (its shared lights
    // and shadow blocks), one DRAW slice per resolved content DrawItem (its draw block), and one MATERIAL slice per
    // resolved material entry (the material block shared by every draw that names it - see FrameHead::Material). A
    // full-screen packet binds neither draw nor material. Counting from the resolved plans uses the same predicates
    // the recorder does, so a skipped/resolved-nothing command cannot inflate the demand; the head has already claimed
    // the passes it will run, so the ring is sized for the whole frame HERE instead of discovering the shortage draw
    // by draw and skipping the rest of the picture (a skipped draw also reports `vk.content.uniform_ring_full`).
    // Every material entry is created by a successful content planCommand (see ContentPlanner::resolveTextures), so
    // the head's entry count IS the distinct-material count for this frame.
    FrameScratch::SliceCounts slice_counts{};
    slice_counts.material_slices = frame_head_.materials().size();
    for (const FrameHead::Pass& pass : frame_head_.passes()) {
        if (pass.draw == nullptr) {
            continue;
        }
        const std::span<const FrameHead::Packet> packets = pass.packets();
        for (std::size_t packet_index = 0U; packet_index < pass.draw->packets.size(); ++packet_index) {
            const vn::graphics::DrawPacket& description = pass.draw->packets[packet_index];
            if (!vn::graphics::packetDraws(description)) {
                continue;
            }
            ++slice_counts.packet_slices;
            if (description.kind == vn::graphics::DrawKind::Fullscreen) {
                continue;
            }
            for (const FrameHead::DrawPlan& plan : packets[packet_index].plans()) {
                if (plan.pipeline == VK_NULL_HANDLE) {
                    continue; // the recorder skips exactly this plan before reserving any slice
                }
                ++slice_counts.draw_slices;
            }
        }
    }
    scratch_.beginFrame(slice_counts);
    // AND A NEW COMMAND BUFFER HOLDS NO STATE (see ContentDraw::beginFrame): the recorder's shadow of what is already
    // stated starts empty, so the first draw of every frame states its own; its material state vector is sized to the
    // head's material entries so each draw indexes it directly.
    recorder_.beginFrame(frame_head_.materials().size());
    // The pass count was taken from the frame's shape above (a pass whose draws were all skipped is still a pass
    // that ran); what the loop below adds is the draw packets this backend actually recorded.

    const std::span<const FrameHead::Pass> passes = frame_head_.passes();
    for (std::size_t pass_index = 0; pass_index < passes.size(); ++pass_index) {
        recordPass(passes[pass_index], pass_index);
    }
    if (!recording_.content_refused) {
        content_report_.rearm(); // every draw the frame named was recorded: the episode is over
    }
    if (!recording_.lights_dropped) {
        lights_report_.rearm(); // every draw's lights fit the block: the light-overflow episode is over
    }

    // THE PRESENT TRANSITION, after the window's last pass and before the command buffer ends: every window pass
    // stores into COLOR_ATTACHMENT_OPTIMAL, and vkQueuePresentKHR reads PRESENT_SRC_KHR.
    if (recording_.window_acquired && recording_.window != nullptr) {
        recording_.window->recordPresentTransition(commands_, &barrier_tally_);
    }

    if (recording_.per_pass_clock) {
        // THE FRAME'S END waits for everything, like every other boundary: what follows the last pass (the present
        // transition, the frame's own tail) belongs to no pass - the honest split, because no pass asked for it.
        owner_.device_table.vkCmdWriteTimestamp2(commands_, kPassClockBoundaryStage, timestamp_pool_, 1U);
    }
    if (recording_.frame_labelled) {
        owner_.endLabel(commands_);
    }

    if (owner_.device_table.vkEndCommandBuffer(commands_) != VK_SUCCESS) {
        owner_.report(
            deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::SubmissionFailed, u8"vk.frame.end_failed", u8"vk: vkEndCommandBuffer failed"));
        // NOTHING WAS SUBMITTED, SO NOTHING MOVED: the records this pass walk advanced are put back (see
        // rewindUnrunFrame), and the acquired window image is given back rather than left signalled and unpresented.
        // The command buffer stays this driver's - the next frame's begin resets it. The picture this frame promised
        // did not arrive, and its answer says so (see FrameRecording::unrunOutcome).
        rewindUnrunFrame();
        owner_.caches.endFrame(uploadBatch(), false);
        return false;
    }
    return true;
}

bool FrameDriver::submitFrame(FrameRun& run)
{
    // THE SUBMISSION'S PROTOCOL IS THE DEVICE'S (see DeviceCore::submitAndWait): the 1.3 submit form, the queue lock,
    // the refuse-next-submit door, the completion evidence and the fence reset live there.
    // THE WINDOW'S SEMAPHORES: the acquire signalled image_available, the submit waits on it and signals
    // render_finished, and the present waits on that. One frame at a time (the device waits on its fence below), so
    // one pair per window target is enough.
    const VkSemaphore wait_semaphore   = recording_.window_acquired ? recording_.window->imageAvailableSemaphore() : VK_NULL_HANDLE;
    const VkSemaphore signal_semaphore = recording_.window_acquired ? recording_.window->renderFinishedSemaphore() : VK_NULL_HANDLE;
    const DeviceCore::SubmissionOutcome result =
        owner_.submitAndWait(commands_, completion_, wait_semaphore, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, signal_semaphore);
    run.submitted = result.submitted;
    if (result.submitted) {
        ++books_.progress.submitted;
    }
    if (result.completed) {
        ++books_.progress.completed;
        // THE PAIR IS READABLE NOW (the fence says the frame ran): one read, one value, and the report carries it as
        // the frame's device time (see FrameTiming). THE FIELD OPENED DISENGAGED (see where the books open), and this
        // read is the only thing that engages it - so a frame the timestamps did not sample, and a read the driver would
        // not answer, both stay absent rather than repeating a number this frame never measured.
        if (std::optional<vn::graphics::FrameTiming> timing = readPassTimings(static_cast<std::uint32_t>(frame_head_.passes().size()))) {
            books_.timing = std::move(*timing);
        }
    }
    // THE FILL IS PROVABLY COMPLETE (ResidencyClaims rule 2): every geometry this frame uploaded becomes usable by
    // every driver. A frame the fence did not complete publishes nothing - its claim is withdrawn when `frame_admissions_`
    // dies at the end of this call, so no key is left Uploading (`P1`).
    if (result.completed) {
        frame_admissions_.publishAll();
    }
    // The per-draw uniform buffers were named by the command buffer that just finished (or failed to): the queue is
    // idle either way, so the bytes can go - and only THIS driver's texture staging, never a frame that is still
    // recording (see ContentBatchId).
    owner_.caches.endFrame(uploadBatch(), result.completed);

    if (!result.completed) {
        // THE FRAME DID NOT RUN, SO ITS COMMANDS MOVED NOTHING: the same rewind the end-of-buffer failure takes (see
        // rewindUnrunFrame). A submit that failed wrote no pixel; a fence that failed may have written some, and
        // treating it as "did not run" is the SAFE reading - `Undefined` discards content instead of loading a picture
        // nobody can vouch for.
        rewindUnrunFrame();
        // A LOST DEVICE GETS ITS OWN SENTENCE, ONCE (see noteDeviceLost); the generic one is for the failures a retry
        // can still fix, which is the difference that matters to a host.
        if (!result.lost) {
            owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::SubmissionFailed,
                                          u8"vk.frame.did_not_complete",
                                          u8"vk: the frame's command buffer did not run to completion"));
        }
    }
    return result.completed;
}

std::optional<vn::graphics::FrameTiming> FrameDriver::readPassTimings(const std::uint32_t pass_count)
{
    if (!recording_.per_pass_clock) {
        return std::nullopt;
    }
    recording_.stamp_values.resize(recording_.query_count, 0U);
    const std::vector<std::uint64_t>& stamps = recording_.stamp_values;
    if (owner_.device_table.vkGetQueryPoolResults(owner_.device,
                                                 timestamp_pool_,
                                                 0U,
                                                 recording_.query_count,
                                                 recording_.stamp_values.size() * sizeof(std::uint64_t),
                                                 recording_.stamp_values.data(),
                                                 sizeof(std::uint64_t),
                                                 VK_QUERY_RESULT_64_BIT) != VK_SUCCESS ||
        stamps[1] <= stamps[0]) {
        return std::nullopt;
    }
    const double              to_micros = static_cast<double>(owner_.timestamp_period) / 1000.0;
    vn::graphics::FrameTiming timing;
    timing.gpu_micros = static_cast<std::uint64_t>(static_cast<double>(stamps[1] - stamps[0]) * to_micros);
    // PER-PASS ATTRIBUTION, in EXECUTION order: pass i spans the boundary that ENDED the pass before it to its own (the
    // frame's start for the first), and the name is the frame's own - a report a host can match against the plan it
    // read (see PassTiming).
    const std::span<const FrameHead::Pass> passes = frame_head_.passes();
    timing.passes.reserve(pass_count);
    for (std::uint32_t index = 0; index < pass_count; ++index) {
        const std::uint64_t      from = index == 0U ? stamps[0] : stamps[1U + index];
        const std::uint64_t      to   = stamps[2U + index];
        vn::graphics::PassTiming entry;
        if (passes[index].entry != nullptr && passes[index].entry->pass != nullptr) {
            entry.pass = passes[index].entry->pass->name();
        }
        entry.gpu_micros = to > from ? static_cast<std::uint64_t>(static_cast<double>(to - from) * to_micros) : 0U;
        timing.passes.push_back(std::move(entry));
    }
    return timing;
}

PresentOutcome FrameDriver::presentFrame(const bool completed)
{
    // THE FRAME'S TAIL: the executor is what presents the frame it ran (see RenderFrameExecutor::executeFrame).
    // THE ANSWER IS THE FRAME'S PROMISE, NOT THE IMAGE'S HOLD (see FrameRecording::picture_owed): a frame that took the
    // surface's image owes it a picture, and only a present keeps that promise. The give-back above returns the IMAGE
    // and deliberately keeps the promise, so the one failure a host must act on (`PresentOutcome::Lost`) is reachable
    // on the paths it exists for - and a frame that never took an image answers `Skipped`, which is "there was nothing
    // to present" (see PresentOutcome).
    PresentOutcome outcome = PresentOutcome::Skipped;
    if (recording_.picture_owed && recording_.window != nullptr) {
        outcome = completed ? recording_.window->present() : recording_.unrunOutcome();
        if (recording_.window->deviceLost()) {
            // A present that found the device gone is the same session-level fact as a lost submit: one report, and
            // the frame's Lost outcome is what the host acts on (see PresentOutcome::Lost).
            (void)owner_.noteDeviceLost(VK_ERROR_DEVICE_LOST, "vkQueuePresentKHR");
        }
        if (outcome == PresentOutcome::Presented) {
            ++books_.progress.presented;
        }
    }
    return outcome;
}

void FrameDriver::reportReentry(const char8_t* const sentence)
{
    if (!frame_reentry_report_.shouldReport()) {
        return;
    }
    owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                  DiagnosticCategory::PassProtocolViolation,
                                  u8"vk.session.frame_reentry",
                                  vn::String(sentence)));
}

void FrameDriver::transitionSampleSources(const FrameHead::Pass& pass_run)
{
    const PassDraw&           draw          = *pass_run.draw;
    std::vector<MovedLayout>& moved_layouts = recording_.moved_layouts;
    // THE PASS' TEXTURE UPLOADS ALREADY RAN, at the frame head, on this same command buffer (see above): an upload
    // records image barriers and copies, neither legal inside a rendering instance - which is why the head runs
    // before the first pass begins. Nothing here consults the caches.

    // A SOURCE A FULL-SCREEN DRAW SAMPLES is about to be read: transition it to SHADER_READ_ONLY now, where an image
    // barrier is unambiguously allowed (before any rendering instance begins). ONE SOURCE, ONE DEPENDENCY: its
    // pictures move together (`BarrierBatch`), so a pass sampling a four-attachment G-buffer states one command
    // rather than four - and every record it writes stays in step with the barrier that moves it.
    for (std::size_t draw_index = 0; draw_index < draw.packets.size(); ++draw_index) {
        // THE RECORD IS THE CLAIM'S, NOT A LOOKUP: `resolveReadSet` resolved it with the write set
        // and the pass slot keeps it, so this loop reads a value and takes no target-map lock - and a release that
        // landed after the claim cannot make the picture disappear between here and the draw.
        const std::shared_ptr<TargetObjects>& source_entry = pass_run.sources[draw_index];
        if (source_entry == nullptr) {
            continue;
        }
        // EVERY PICTURE THE DRAW SAMPLES MOVES, each from its OWN record: one image per colour attachment, and a
        // readback may have moved one of them while the others stayed. The picture is `colors` in both shapes - the
        // resolve images on a multisampled target, whose sample buffers nothing may sample.
        TargetObjects& sampled = *source_entry;
        if (sampled.colors.size() > detail::kFullscreenSamplerBindings) {
            continue; // the recorder refuses a source wider than the ABI's sampler bindings (ContentDraw::recordFullscreen)
        }
        std::array<VkImageMemoryBarrier2, kMaxColorAttachments> sampled_moves{};
        BarrierBatch                                            sampled_batch(owner_.device_table, commands_, sampled_moves, &barrier_tally_);
        for (std::size_t index = 0; index < sampled.colors.size(); ++index) {
            const ImageLayout previous = sampled.color_layouts[index];
            if (!sampled_batch.move(sampled.colors[index], sampled.color_layouts[index], ImageLayout::ShaderReadOnly, VK_IMAGE_ASPECT_COLOR_BIT)) {
                continue; // an earlier pass of this frame already stated it
            }
            // THE REWIND LOG (see rewindUnrunFrame): this picture belongs to ANOTHER target, so a failed frame has to
            // put the record back exactly - not to `Undefined`, which would discard a picture an earlier frame wrote.
            moved_layouts.push_back(MovedLayout{ &sampled, index, false, previous });
        }
        sampled_batch.flush();

        // THE SOURCE'S DEPTH PICTURE FOLLOWS ITS COLOUR ATTACHMENTS INTO THE FULL-SCREEN ABI (see
        // ContentAbi.hpp's `kFullscreenSamplerBindings` and ContentDraw::FullscreenSource): the depth is bound at
        // the binding right after the colours, so it has to be in the sampled layout by the time the pass begins -
        // exactly like the shadow map below, and through the same one-image verb (it carries its own record,
        // including a multisampled target's resolve picture). No picture, no binding: a colour-only source and a
        // borrowed depth answer a null view, and the recorder drops back to the stand-in.
        if (sampled.desc.sampled_depth && sampled.colors.size() < detail::kFullscreenSamplerBindings &&
            sampled.depthPicture() != VK_NULL_HANDLE) {
            const ImageLayout previous = sampled.depthPictureLayout();
            if (previous != ImageLayout::ShaderReadOnly) {
                // THE REWIND LOG (see rewindUnrunFrame), the depth half: the record is reached through the accessors
                // because a resolved or borrowed picture is not this target's field (see MovedLayout).
                moved_layouts.push_back(MovedLayout{ &sampled, 0U, true, previous });
                (void)sampled.transitionDepthPicture(owner_.device_table, commands_, ImageLayout::ShaderReadOnly, &barrier_tally_);
            }
        }
    }

    // THE SHADOW MAP THIS PASS SAMPLES: the CLAIM resolved it (see resolveShadowSource) and the pass slot keeps the
    // record, so what is left here is the one command it needs - the picture moves to SHADER_READ_ONLY before the
    // pass begins, because a barrier is not legal inside a rendering instance. IT IS THE PICTURE that moves: on a
    // multisampled map that is the resolved depth image, which is also the only one a shader may sample.
    if (pass_run.shadow_map != nullptr) {
        TargetObjects&    sampled  = *pass_run.shadow_map;
        const ImageLayout previous = sampled.depthPictureLayout();
        if (previous != ImageLayout::ShaderReadOnly) {
            // THE REWIND LOG (see rewindUnrunFrame): this picture belongs to ANOTHER target, so a frame that never
            // reaches the queue has to put the record back exactly - not to `Undefined`, which would discard a
            // picture an earlier frame wrote.
            moved_layouts.push_back(MovedLayout{ &sampled, 0U, true, previous });
            (void)sampled.transitionDepthPicture(owner_.device_table, commands_, ImageLayout::ShaderReadOnly, &barrier_tally_);
        }
    }
}

void FrameDriver::recordPass(const FrameHead::Pass& pass_run, const std::size_t pass_index)
{
    const PassDraw& draw = *pass_run.draw;
    // THE PASS' REGION OPENS BEFORE ITS ENTRY BARRIERS and closes after its instance: a capture tool then shows
    // exactly what the pass caused, which is the same split the timestamp queries report (see PassTiming).
    constexpr float kPassLabelColor[4]{ 0.62F, 0.62F, 0.62F, 1.0F };
    const bool pass_labelled =
        pass_run.entry != nullptr && pass_run.entry->pass != nullptr && owner_.beginLabel(commands_, pass_run.entry->pass->name().c_str(), kPassLabelColor);
    if (pass_labelled) {
        ++debug_labels_;
    }

    transitionSampleSources(pass_run);

    // WHAT THIS PASS LOADS AND CLEARS: ONE RULE, ONE HOME (see DynamicRendering::resolveAttachmentOps). The only input that
    // differs between the two kinds of target is "does this set already hold a picture to keep": an off-screen set
    // answers from its own record, and a window from what THIS frame has already written into the acquired image (its
    // content before that belongs to the presentation engine, not to the host).
    std::array<ResolvedAttachment, kMaxColorAttachments> color_ops{};
    const PassTarget&                                    target   = pass_run.target;
    // WHAT A LOAD MAY KEEP: an off-screen single-sampled set holds its picture from an earlier frame (`holdsPicture`),
    // while a multisampled set's sample buffers are discarded by each frame's last writer and never cross a frame - so
    // its first pass of this frame has nothing to load and only a set an earlier pass of THIS frame wrote may preserve
    // samples (see `resolvesSampleBuffers`). The window uses its own this-frame ledger for the same reason.
    const bool written_this_frame =
        target.isWindow() ? recording_.window_written : recording_.targetWritten(target.targetRecord());
    const bool preserve = target.isMultisampled()
                              ? written_this_frame
                              : (target.isWindow() ? recording_.window_written : target.holdsPicture());
    const PassAttachmentOps                              ops =
        resolveAttachmentOps(preserve, draw.attachment_policy.has_value() ? &*draw.attachment_policy : nullptr, color_ops, target.colorCount());

    // A BORROWED DEPTH'S LAYOUT RECORD BELONGS TO THE LENDER, and `target.begin` writes it to DepthAttachment:
    // log the lender's previous value BEFORE the pass opens, so a frame that never reaches the queue puts it back
    // exactly (see rewindUnrunFrame). The borrower's own reset cannot do it: the record is not its own.
    if (TargetObjects* const lender = target.borrowedDepthLender(); lender != nullptr) {
        const ImageLayout previous = lender->depthPictureLayout();
        if (previous != ImageLayout::DepthAttachment) {
            recording_.moved_layouts.push_back(MovedLayout{ lender, 0U, true, previous });
        }
    }
    // THE SET OWNS THE TRANSITIONS AND THE INSTANCE (see PassTarget::begin): the layouts each attachment is in are the
    // owner's bookkeeping, so the recorder cannot disagree with them.
    target.begin(owner_.device_table, commands_, ops, &barrier_tally_);
    if (target.isWindow()) {
        recording_.window_written = true; // from here on, a later window pass keeps what this one draws
    }
    else if (target.isMultisampled()) {
        recording_.noteTargetWritten(target.targetRecord()); // this frame's samples exist from here on
    }
    // WHAT THIS PASS RECORDS WITH (see DrawScope): the command buffer, its rectangle, the frame's head and the map it
    // samples - stated once per pass instead of once per draw.
    const ShadowSource           shadow = pass_run.shadow;
    const ContentDraw::DrawScope scope  = ContentDraw::DrawScope::forPass(commands_, target.extent(), frame_head_, shadow, draw);
    // WHAT THIS PASS DRAWS: the frame head's plans and resolved bindings, in the draw packet's own order. Every
    // command inside a packet becomes one GPU draw (the plan selected the pipeline, one `DrawItem` = one indexed
    // draw). The frame's DRAWING-CALL count was taken from the frame's shape above - a packet is the description,
    // not its commands.
    // THE LIGHT OVERFLOW IS REPORTED WHERE THE BLOCK IS PACKED (see ContentDraw::LightCounts): the recorder
    // answers how many announced typed lights the block carries, and a draw that leaves one out says so ONCE per
    // episode - the promise `LightAbi.hpp`'s `kMaxLights` note makes. It does not set `content_refused`: the draw
    // itself was recorded, and a persistent overflow must not keep the refusal episode open.
    const auto report_dropped_lights = [this](const ContentDraw::LightCounts& lights) {
        if (!lights.dropsAny()) {
            return;
        }
        recording_.lights_dropped = true;
        if (!lights_report_.shouldReport()) {
            return;
        }
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                      DiagnosticCategory::ChannelIgnored,
                                      u8"vk.content.lights_ignored",
                                      vn::String(u8"vk: the light block carries ") + vn::String::number(lights.represented) + vn::String(u8" of the ") +
                                          vn::String::number(lights.announced) + vn::String(u8" typed lights this draw announced (it has ") +
                                          vn::String::number(vn::graphics::kMaxLights) + vn::String(u8" slots); the rest light nothing")));
    };
    for (std::size_t packet_index = 0; packet_index < draw.packets.size(); ++packet_index) {
        const DrawPacket&        description = draw.packets[packet_index];
        const FrameHead::Packet& packet      = pass_run.packets()[packet_index];
        if (!description.view.camera.present) {
            continue; // a packet with no camera records nothing (and has no plan to index)
        }
        // THE HEAD'S REFUSAL IS REPORTED WHERE THE DRAW IS (see planCommand): the code travels with the sentence
        // instead of being guessed at the sink, and a packet whose later commands DID resolve still records them.
        if (packet.refusal.isRefused()) {
            reportContentRefusal(packet.refusal);
        }
        ContentRefusal           refusal;
        ContentDraw::LightCounts lights;
        if (description.kind == vn::graphics::DrawKind::Fullscreen) {
            // THE FULL-SCREEN ABI: the source's colour attachments, bound in order - from the record the CLAIM
            // resolved (see resolveReadSet), which the pass slot keeps alive for the whole pass. A source this
            // device never built stays null and answers an empty span, which makes the recorder report (and skip)
            // the draw.
            ContentDraw::FullscreenSource source{};
            if (const std::shared_ptr<TargetObjects>& source_entry = pass_run.sources[packet_index]; source_entry != nullptr) {
                source = ContentDraw::FullscreenSource::fromTarget(*source_entry);
            }
            recorder_.recordFullscreen(scope, description, packet.plans().front(), source, &refusal, &lights);
        }
        else {
            recorder_.record(scope, description, packet.plans(), &refusal, &lights);
        }
        report_dropped_lights(lights);
        if (refusal.isRefused()) {
            // THE CAUSE WAS NAMED WHERE IT WAS KNOWN (see ContentRefusal), so this report FORWARDS the value the
            // recorder built - the code travels with the sentence instead of being guessed at the sink.
            reportContentRefusal(refusal);
        }
    }
    // THE PASS ENDS: the attachments stay in the rendering layout and the set's own record says so (see beginPass).
    target.end(owner_.device_table, commands_);
    // THE PASS' BOUNDARY, written AFTER it: `ALL_COMMANDS` waits for the pass' own work, so segment i is
    // `boundary i - boundary i-1` (the frame's start for the first pass). The transitions and uploads a pass asks
    // for are recorded before this point, so they are billed to the pass that asked (see PassTiming and C13).
    if (recording_.per_pass_clock) {
        owner_.device_table.vkCmdWriteTimestamp2(commands_, kPassClockBoundaryStage, timestamp_pool_, 2U + static_cast<std::uint32_t>(pass_index));
    }
    if (pass_labelled) {
        owner_.endLabel(commands_);
    }
}

void FrameDriver::rewindUnrunFrame() noexcept
{
    // A FRAME THAT NEVER REACHED THE QUEUE MOVED NOTHING (see TargetObjects' note on records following the recorded
    // COMMANDS). Two answers, because the two kinds of record have different owners:
    // - THIS FRAME'S OWN ATTACHMENT SETS go back to `Undefined`: their content is what this frame would have written, the
    //   GPU never wrote it, and `Undefined` is the honest AND the safe statement - the next pass clears instead of
    //   loading a picture that is not there (TargetObjects::resetLayouts).
    // - SOMEONE ELSE'S IMAGES go back to EXACTLY what they said: a sampled source or a shadow map may hold a picture an
    //   earlier frame wrote and nothing else can reproduce, so discarding it would be worse than the failure.
    // - AND THE WINDOW'S ACQUIRED IMAGE IS GIVEN BACK, because it was taken from the presentation engine and may not be
    //   re-acquired with the semaphore its acquire signalled (FrameRecording::giveBackWindowImage, which returns the
    //   image and keeps the frame's promise - that promise is what the caller's answer reads).
    //
    // ORDER MATTERS: restore the moved-layout log FIRST and reset this frame's own targets SECOND. A target this frame
    // wrote and later sampled appears in the log with the intermediate attachment layout as its `previous`, so
    // resetting the targets first and replaying the log would put that intermediate layout back over `Undefined` - a
    // failed frame would claim an attachment layout for an image the GPU never wrote. Restoring the log first lets the
    // own-target reset be the last word for every image this frame owns while external sources / lenders keep their
    // exact pre-frame record.
    const std::vector<MovedLayout>& moved_layouts = recording_.moved_layouts;
    for (auto moved_entry = moved_layouts.rbegin(); moved_entry != moved_layouts.rend(); ++moved_entry) {
        const MovedLayout& moved = *moved_entry;
        if (moved.images == nullptr) {
            continue;
        }
        // REVERSE ORDER: two moves may have touched one record, and the last move's `previous` is what the
        // earlier move left - putting them back forward would leave the first record's value in place of the
        // value the GPU last saw.
        if (moved.depth_picture) {
            moved.images->setDepthPictureLayout(moved.previous);
        }
        else if (moved.color_index < moved.images->color_layouts.size()) {
            moved.images->color_layouts[moved.color_index] = moved.previous;
        }
    }
    for (const FrameHead::Pass& item : frame_head_.passes()) {
        // A WINDOW PASS OWES NOTHING HERE: its image is given back below, and the next acquire states its own
        // starting layout (see PassTarget::rewind).
        item.target.rewind();
    }
    recording_.giveBackWindowImage();
}

vn::graphics::PrepareReport FrameDriver::prepareFrame(const FrameDescription& frame, PresentTarget* present_to)
{
    using vn::graphics::EngineNotReadyReason;
    using vn::graphics::PrepareReport;

    // THE SAME GATE AS executeFrame, because a warm-up records and may submit a transfer batch of its own (see
    // ADR-2026-11-14): a warm-up racing a frame would share this driver's command pool. `Refused` carries no reason -
    // the report says which refusal it was (see executeFrame).
    const FrameGate::Exclusive frame_lease = frames_.enterExclusive();
    if (!frame_lease) {
        reportReentry(u8"vk: a warm-up was started from the thread that is already driving a frame (a hook or a sink drove "
                      u8"another engine); it was refused - one driver drives one frame at a time");
        return PrepareReport{ PrepareReport::Outcome::Refused };
    }

    // THE SAME GATE AS executeFrame, in its SHARED form: a warm-up records transfers only, so it may overlap another
    // driver's frame - but never a frame of this thread (both gates answer an empty lease for that), which is
    // `Refused` here because a warm-up records and may submit, exactly like a frame.
    const FrameGate::Shared device_body = owner_.body_gate.enterShared();
    if (!device_body) {
        reportReentry(u8"vk: a warm-up was started from a thread that is already inside a frame of this device (a hook or "
                      u8"a sink drove another engine); it was refused - a thread drives one frame at a time");
        return PrepareReport{ PrepareReport::Outcome::Refused };
    }

    if (!(owner_.device != VK_NULL_HANDLE && !owner_.device_lost)) {
        // "There is nothing to prebuild" and "the device is not up" are different answers (see PrepareReport).
        return PrepareReport{ PrepareReport::Outcome::NotReady, EngineNotReadyReason::NotInitialized };
    }

    // WHICH SURFACE THE FRAME NAMES - the same resolution executeFrame makes (see resolvePresenter), minus everything
    // that would touch it: nothing is acquired, resized or presented, and the frame water level does not move (see
    // RenderFrameExecutor::prepareFrame, P11). The ONE command buffer this call records holds transfers only.
    WindowTarget* window = resolvePresenter(present_to);
    if (present_to != nullptr) {
        if (window == nullptr) {
            if (owner_.prepare_target_report.shouldReport()) {
                owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.window.foreign_target",
                                              u8"vk: a frame named a surface target this device did not hand out; nothing was prepared"));
            }
            return PrepareReport{ PrepareReport::Outcome::Refused };
        }
        owner_.prepare_target_report.rearm(); // the frame named a target this device handed out
    }

    // THE WARM-UP OPENS THE SAME FRAME RUN AS A RECORDED FRAME (see FrameRun): token, admissions, head/recording
    // and target claims open together and are released in reverse on every exit - a release announced while the
    // warm-up runs sees a frame body, and a transfer-only submit takes a SUBMISSION number like any other (see
    // SubmissionTimeline). A warm-up that records nothing spends the token without becoming a submission. It keeps
    // `publishes_books == false`: its answer is the PrepareReport below, not the frame books.
    FrameRun      run{ *this, frame, false };
    PrepareReport report;
    report.outcome = PrepareReport::Outcome::Prepared;
    // THE ONE THING THIS CALL MAY SUBMIT IS A TRANSFER BATCH OF ITS OWN (see RenderFrameExecutor::prepareFrame and
    // ADR-2026-11-14): the builds that need a command buffer - the 1x1 stand-in and every material texture of a pass -
    // are recorded on one command buffer here, submitted on the device's own fence and waited for before this call
    // answers. It is NOT a frame: no swapchain image is acquired, no rendering instance opens, nothing is drawn or
    // presented, and `books_.progress` does not move. The buffer is the DRIVER's (see create) and is begun only when the
    // walk claimed a pass.

    // THE WORKLOAD THE FRAME ASKS FOR, computed by the SDK (see FrameCounts): one definition shared by every backend,
    // and the rule is the one a recorded frame's `FrameCounters` follows (a pass that draws something or announces a
    // clear).
    const vn::graphics::FrameCounts counts = vn::graphics::frameCountsOf(frame);
    report.passes                          = counts.passes;
    report.draw_packets                    = counts.draw_packets;
    report.draws                           = counts.draws;

    // A WARM-UP WALKS THE SAME PASSES A FRAME WOULD (see claimPasses): one rule for "which passes can this device run,
    // and which claims does each take", so a preparation cannot build what a frame would not run - or skip a claim a
    // frame must take (the depth LENDER among them, which the old second walker had lost). @ref PassMode::Prepare is the
    // only difference: nothing is acquired, presented or counted. Its strong references end with the run's destructor.
    (void)claimPasses(frame, window, PassMode::Prepare, run.claims(), frame_head_, recording_);

    // THE BATCH IS OPENED BEFORE THE HEAD RESOLVES, because the head RECORDS the copies (see resolveFrameHead): a
    // buffer-to-image copy and its transition may not be recorded inside a rendering instance, and a warm-up's only
    // command buffer is this one. A frame nothing can be built for never begins it.
    bool batch_open{ false };
    if (!frame_head_.passes().empty()) {
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (owner_.device_table.vkBeginCommandBuffer(commands_, &begin) == VK_SUCCESS) {
            batch_open = true;
        }
        else {
            owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::SubmissionFailed,
                                          u8"vk.prepare.batch_failed",
                                          u8"vk: the preparation's transfer batch could not be recorded; nothing was prepared"));
        }
    }
    if (batch_open) {
        // THE SAME RESOLUTION A RECORDED FRAME RUNS (see resolveFrameHead): programs, streams, pipelines and every
        // texture upload, so the frame that follows finds all of it resident and records nothing.
        resolveFrameHead(frame_head_, frame_admissions_);
        // WHAT THE HEAD COULD NOT RESOLVE IS REPORTED HERE, the way the frame path reports it where the draw is.
        for (const FrameHead::Pass& pass_head : frame_head_.passes()) {
            for (const FrameHead::Packet& packet : pass_head.packets()) {
                if (packet.refusal.isRefused()) {
                    reportContentRefusal(packet.refusal);
                }
            }
        }
    }

    // THE BATCH RUNS BEFORE THIS CALL ANSWERS: one submit on the device's frame fence, no semaphore (nothing was
    // acquired, so the queue has nothing to wait for), one wait, and the staging buffers go as soon as the copies
    // have run - the release the frame path reaches through ContentCaches::endFrame(batch, completed) -> ContentImages::batchCompleted.
    // WHETHER THE WARM-UP'S FILL IS PROVABLE (F4): a batch that never closed or never ran publishes nothing, and the
    // geometries it claimed are withdrawn when the run's destructor clears the admissions - so no key is left Uploading.
    bool transfers_completed = true;
    if (batch_open) {
        transfers_completed = submitWarmupBatch(run);
    }

    // THE BATCH IS CLOSED ON EVERY PATH (see ContentCaches::endFrame): what ran is published, what did not is parked -
    // and a call that never opened a command buffer has no batch to close (the call is a no-op then). THE BATCH IS THE
    // DRIVER'S, not the verb's: a warm-up records its copies into the same book its frames use, so the fence it waits
    // for is the evidence for both (@ref FrameDriver::uploadBatch).
    owner_.caches.endFrame(uploadBatch(), transfers_completed);

    // THE WARM-UP'S FILL IS PROVABLY COMPLETE (ResidencyClaims rule 2): publish every geometry it built. A batch with
    // zero work submits nothing, and nothing was pending - the fills were host copies - so that path publishes too.
    if (transfers_completed) {
        frame_admissions_.publishAll();
    }

    // WHAT THIS CALL BUILT, not what is resident: a second prepare of an unchanged frame answers zeros (see
    // PrepareReport). `uploads` counts BOTH kinds FrameUploads reports - the streams this call uploaded and the
    // textures it made resident (see ADR-2026-11-14). `sets` stays 0 because no descriptor set outlives a frame here.
    if (!recording_.content_refused) {
        content_report_.rearm(); // every draw the call named was prepared: the episode is over
    }
    if (!recording_.claim_refused) {
        claim_conflicts_.clear(); // no pass lost its target this preparation: the conflict episode is over
    }
    const ContentTotals after = owner_.contentNumbers();
    report.halves             = after.program_builds - run.before.program_builds;
    report.pipelines          = after.pipeline_builds - run.before.pipeline_builds;
    report.uploads            = (after.stream_builds - run.before.stream_builds) + (after.texture_builds - run.before.texture_builds);
    return report;
}

bool FrameDriver::submitWarmupBatch(FrameRun& run)
{
    if (owner_.device_table.vkEndCommandBuffer(commands_) != VK_SUCCESS) {
        // THE BUFFER NEVER CLOSED, so whatever it recorded never ran - and it cannot be recorded again: the copies were
        // already recorded against entries this call made resident. Said plainly, because "the next frame uploads it
        // again" would be a promise the revision check does not keep.
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::SubmissionFailed,
                                      u8"vk.prepare.batch_not_closed",
                                      u8"vk: the preparation's transfer batch could not be closed; the copies it recorded never ran"));
        return false;
    }
    if (!owner_.caches.hasPendingUploads(uploadBatch())) {
        // ZERO WORK, ZERO SUBMIT: an unchanged frame records no copy, so there is nothing to run and nothing is
        // submitted - the property a second prepare of the same frame is observed by (see ADR-2026-11-14).
        return true;
    }
    // THE SUBMISSION'S PROTOCOL IS THE DEVICE'S (see DeviceCore::submitAndWait): a warm-up's transfer batch is submitted
    // work, and work submitted here may name a released object just like a frame's may.
    const DeviceCore::SubmissionOutcome result = owner_.submitAndWait(commands_, completion_);
    run.submitted                              = result.submitted;
    if (!result.completed && !result.lost) {
        // The caller's `ContentCaches::endFrame(uploadBatch(), false)` abandons the batch: the pending entries,
        // their staging and the images this batch replaced are parked, never published (see
        // `ContentImages::batchAbandoned`). This says what actually happened rather than promising a retry: a queue
        // that refuses a submit is a device-level failure (out of memory or lost device), not a content problem.
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::SubmissionFailed,
                                      u8"vk.prepare.batch_not_run",
                                      u8"vk: the preparation's transfer batch did not run (the queue refused it); the images it "
                                      u8"was going to fill were never written"));
    }
    return result.completed;
}

vn::graphics::FrameReport FrameDriver::frameReport() const noexcept
{
    vn::graphics::FrameReport report;
    //
    // THE FRAME'S ANSWER, READ AS ONE VALUE (see answered_books): the books are the frame's, and a host asking "how did
    // it go" while the next frame runs gets the frame that ENDED, whole - never this frame's counters beside last
    // frame's timings, and never a torn read of a field the frame thread is incrementing. What was closed is closed:
    // the copy below is the only thing a reader and a frame body share.
    {
        const std::lock_guard<std::mutex> held(books_mutex_);
        report.counters = answered_books_.counters;
        report.progress = answered_books_.progress;
        report.uploads  = answered_books_.uploads; // the closed frame's own delta; disengaged until a frame ran
        report.timing   = answered_books_.timing;  // the device's own timestamp measurement; disengaged when it keeps none (see FrameTiming)
        report.locking  = answered_books_.locking; // what that frame spent on the cache lock
    }

    vn::graphics::RetentionStats retention;
    retention.released_nodes                                = owner_.released_nodes;
    // THE QUEUE IS THE ONE COUNTING (see releaseLater): a release it could not park idles the device instead, and
    // a report that kept its own number would disagree with `retirementNumbers()` about the same fact.
    const RetirementNumbers retirement_numbers = owner_.retirementNumbers();
    retention.device_waits                                  = retirement_numbers.device_waits;
    if ((owner_.device != VK_NULL_HANDLE && !owner_.device_lost)) {
        // WHAT IS RESIDENT, PER KIND: every residency kind this backend accounts for (streams, textures, programs, and
        // the materials row as a measured zero), composed here where the tables are reachable. Material blocks and
        // descriptor sets are per-frame objects, so no row claims them.
        vn::graphics::ResidencyLedger ledger;
        owner_.noteResidency(ledger);
        retention.residency = std::move(ledger);

        // WHAT THE POOL HOLDS NOW (see DeviceMemory): the byte account the ledger deliberately does not total. It is
        // the DEVICE's figure, not one driver's - a second driver reads the same pool - and the pool answers under its
        // own lock, so this is safe while another session's frame runs. Only the five byte figures travel: the block
        // and slice counters are the witness a test reads from `memoryStats()`, not a host fact.
        const MemoryStats          pool = owner_.allocator.stats();
        vn::graphics::DeviceMemory memory;
        memory.used_bytes       = pool.used_bytes;
        memory.reserved_bytes   = pool.reserved_bytes;
        memory.peak_used_bytes  = pool.peak_used_bytes;
        memory.free_bytes       = pool.free_bytes;
        memory.largest_free_run = pool.largest_free_run;
        report.memory           = memory;
    }
    report.retention = std::move(retention);
    return report;
}

VN_BACKEND_VK_NS_END
