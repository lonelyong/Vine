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
#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/DynamicRendering.hpp>
#include <vine/backend_vk/internal/FrameBuilds.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/backend_vk/internal/FrameRecording.hpp>
#include <vine/backend_vk/internal/FrameScratch.hpp>
#include <vine/backend_vk/internal/ImageLayout.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/backend_vk/internal/WindowTarget.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/DeviceClock.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/FrameGate.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/PrepareReport.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/graphics/RetirementQueue.hpp>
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
 * @brief How often the device clock is sampled: every Nth frame, starting with the first (see `timestamps`).
 *
 * @details
 * - MEASURED, NOT GUESSED: writing the timestamp pair and reading it back costs ~0.8 ms per frame on this machine's
 *   software rasteriser (median 8.30 ms with the clock off, 9.01-9.20 ms with it on, three runs each). A production
 *   backend samples the clock for exactly that reason - a HUD needs a value per second, not per frame.
 * - THE COST IS THE SAMPLED FRAMES' ALONE: with 30, a steady frame pays the clock once in thirty, and the frames in
 *   between answer `FrameReport::timing` DISENGAGED rather than repeating the last value (a report describes the
 *   frame that just ended - see FrameTiming).
 */
constexpr std::uint64_t kTimestampSampleFrames = 30U;

/**
 * @brief Closes this frame's clock token on EVERY exit, then lets the park queue run.
 *
 * @details
 * - A FRAME HAS MANY EARLY RETURNS AND EXACTLY ONE SUCCESS, so "which one happened" is a bool the success path sets and
 *   the destructor acts on. A frame that bailed out before the submit must still close its token: the timeline answers
 *   the SAME open token to the next `begin()` (see FrameTimeline::begin), so leaving one open would run two frames as
 *   one - and the parked releases would never see a watermark.
 * - SUBMITTING IS NOT COMPLETING. The success path reports completion separately, after the fence (see the callers),
 *   and it reports it to the clock as a SUBMISSION's proof (`DeviceClock::noteCompletion`), not as a frame number:
 *   this guard only spends the frame.
 * - THE LAST STEP IS THE QUEUE'S: `advance()` runs after the token is closed, so a frame that just proved completion
 *   releases what that proof allows. Running it in the destructor is what puts it on every path.
 * - ONE HOLD OF THE DEVICE'S CLOCK LOCK (see DeviceCore::clock_mutex): the clock and the queue are single-threaded
 *   value types, and two drivers end their frames on two threads (S6c-2).
 */
struct FrameTokenCloser {
    DeviceCore&              owner;
    vn::graphics::FrameToken token;
    bool                     submitted{ false };

    ~FrameTokenCloser()
    {
        owner.finishFrame(token, submitted);
    }
};

} // namespace

FrameDriver::FrameDriver(DeviceCore& owner_device) noexcept
  : owner(owner_device)
  , recorder(owner_device.caches, scratch)
  , planner(owner_device.caches)
{}

void FrameDriver::setDefaultContentProgram(vn::sptr<const vn::graphics::ShaderProgram> program)
{
    // THE VALUE, NOT THE OBJECT: what a frame records is the text that was current when the host announced it, so a
    // later edit of the program cannot change a frame that is already described.
    const std::lock_guard<std::mutex> program_held(program_mutex);
    default_program = program != nullptr ? program->description() : vn::sptr<const vn::graphics::ShaderProgramDescription>{};
}

FrameDriver::CreateRefusal FrameDriver::create() noexcept
{
    if (owner.device == VK_NULL_HANDLE) {
        return CreateRefusal::NoDevice;
    }
    if (command_pool == VK_NULL_HANDLE) {
        VkCommandPoolCreateInfo info{};
        info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        // A frame re-records ONE buffer, so the pool may reset it; the pool itself lives as long as this driver.
        info.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        info.queueFamilyIndex = owner.queue_family;
        if (owner.device_table.vkCreateCommandPool(owner.device, &info, nullptr, &command_pool) != VK_SUCCESS) {
            command_pool = VK_NULL_HANDLE;
            return CreateRefusal::CommandPool;
        }
    }
    if (completion == VK_NULL_HANDLE) {
        VkFenceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (owner.device_table.vkCreateFence(owner.device, &info, nullptr, &completion) != VK_SUCCESS) {
            completion = VK_NULL_HANDLE;
            return CreateRefusal::Fence;
        }
    }
    // THE FRAME'S COMMAND BUFFER IS PART OF THIS MACHINERY, not of a frame: the pool carries
    // `VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT`, so beginning it per frame resets what the last one recorded.
    if (commands == VK_NULL_HANDLE) {
        VkCommandBufferAllocateInfo info{};
        info.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        info.commandPool        = command_pool;
        info.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        info.commandBufferCount = 1U;
        if (owner.device_table.vkAllocateCommandBuffers(owner.device, &info, &commands) != VK_SUCCESS) {
            commands = VK_NULL_HANDLE;
            return CreateRefusal::CommandBuffer;
        }
    }
    // THE CLOCK WINDOW: the identity this driver keys its own tables by (see DeviceClock). It is NOT completion
    // evidence - the device's watermark counts SUBMISSIONS, so a driver that stops framing stalls nothing.
    if (!clock_window_live) {
        clock_window      = owner.addFrameDriver();
        clock_window_live = true;
    }
    return CreateRefusal::Ok;
}

bool FrameDriver::createScratch() noexcept
{
    return scratch.create(owner.device_table,
                          owner.device,
                          owner.allocator,
                          owner.caches.uniformAlignment(),
                          owner.caches.contentSetLayout(),
                          owner.caches.drawSetLayout(),
                          owner.caches.fullscreenSetLayout());
}

void FrameDriver::destroy() noexcept
{
    // AN UNFINISHED FRAME'S CLAIMS MUST NOT OUTLIVE THE TABLES THEY NAME: clearing here is idempotent when every frame
    // path already ran its guard, and keeps a driver destroyed between frames from parking a stale ticket.
    frame_builds.clear();
    // THE SCRATCH GOES FIRST of this driver's objects: its descriptor pool holds the cached sets, and the device's
    // layouts (which the sets were allocated against) outlive it - `DeviceCore` destroys the scratch before the
    // caches, and this call is idempotent for the paths that reach a destroy without a shutdown.
    scratch.destroy();
    // THE IDENTITY LEAVES FIRST: a device clock that still lists this driver lets it key a table nothing will read
    // again; the completion watermark never consulted it, so nothing about released objects changes here.
    if (clock_window_live) {
        owner.removeFrameDriver(clock_window);
        clock_window_live = false;
    }
    if (owner.device != VK_NULL_HANDLE) {
        if (completion != VK_NULL_HANDLE) {
            owner.device_table.vkDestroyFence(owner.device, completion, nullptr);
            completion = VK_NULL_HANDLE;
        }
        if (command_pool != VK_NULL_HANDLE) {
            // THE BUFFER GOES WITH ITS POOL: freeing it first keeps the two handles in step when only one of them
            // exists (a create that failed after the pool), and the pool's own destruction would free it anyway.
            if (commands != VK_NULL_HANDLE) {
                owner.device_table.vkFreeCommandBuffers(owner.device, command_pool, 1U, &commands);
                commands = VK_NULL_HANDLE;
            }
            owner.device_table.vkDestroyCommandPool(owner.device, command_pool, nullptr);
            command_pool = VK_NULL_HANDLE;
        }
        if (timestamp_pool != VK_NULL_HANDLE) {
            owner.device_table.vkDestroyQueryPool(owner.device, timestamp_pool, nullptr);
            timestamp_pool = VK_NULL_HANDLE;
        }
    }
    timestamps        = false;
    timestamp_queries = 0U;
    clock_frames      = 0U;
    books             = FrameBooks{};
    {
        // THE ANSWER GOES WITH THE SESSION: a report read after this driver is destroyed must not describe a frame
        // whose objects no longer exist.
        const std::lock_guard<std::mutex> held(books_mutex);
        answered_books = FrameBooks{};
    }
    default_program = nullptr;
}

bool FrameDriver::ensureTimestampQueries(const std::uint32_t needed) noexcept
{
    if (timestamp_pool != VK_NULL_HANDLE && timestamp_queries >= needed) {
        return true;
    }
    if (timestamp_pool != VK_NULL_HANDLE) {
        owner.device_table.vkDestroyQueryPool(owner.device, timestamp_pool, nullptr);
        timestamp_pool    = VK_NULL_HANDLE;
        timestamp_queries = 0U;
    }
    VkQueryPoolCreateInfo info{};
    info.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType  = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = needed;
    if (owner.device_table.vkCreateQueryPool(owner.device, &info, nullptr, &timestamp_pool) != VK_SUCCESS) {
        timestamp_pool    = VK_NULL_HANDLE;
        timestamp_queries = 0U;
        return false;
    }
    timestamp_queries = needed;
    return true;
}

void FrameDriver::closeFrameBooks(const ContentTotals& before, const vn::graphics::FrameCounters& counters) noexcept
{
    const ContentTotals after = owner.contentNumbers();
    books.counters            = counters;
    // `stream_releases` / `texture_releases` stay 0 for a frame: this device only lets go when a host says so, which
    // happens BETWEEN frames - and an explicit release is an announcement, not a frame's own number (see
    // FrameUploads). A texture a new revision replaced is a BUILD (it never stopped being resident).
    vn::graphics::FrameUploads frame_uploads;
    frame_uploads.stream_uploads  = after.stream_builds - before.stream_builds;
    frame_uploads.stream_bytes    = after.stream_bytes - before.stream_bytes;
    frame_uploads.texture_uploads = after.texture_builds - before.texture_builds;
    frame_uploads.texture_bytes   = after.texture_bytes - before.texture_bytes;
    books.uploads                 = frame_uploads;
    // WHAT THE FRAME SPENT ON THE CACHE LOCK, as the same kind of delta (see FrameLocking): the head's one hold plus
    // anything a host verb slipped in while this frame ran - a steady frame is a CONSTANT here, whatever it draws.
    vn::graphics::FrameLocking locking;
    locking.acquisitions = after.cache_lock_acquisitions - before.cache_lock_acquisitions;
    locking.waits        = after.cache_lock_waits - before.cache_lock_waits;
    books.locking        = locking;
    // THE FRAME IS ANSWERED (see answered_books): everything it measured - the counters, this frame's uploads, the lock's
    // cost, and the device time its fence wait made readable - becomes the value a host reads, in ONE copy under the
    // lock. After this point the frame thread touches `books` no more, which is what makes the answer a closed value
    // rather than a table someone may still be filling.
    {
        const std::lock_guard<std::mutex> held(books_mutex);
        answered_books = books;
    }
}

WindowTarget* FrameDriver::resolvePresenter(PresentTarget* const present_to) const noexcept
{
    if (present_to == nullptr) {
        return nullptr;
    }
    auto* candidate = dynamic_cast<WindowTarget*>(present_to);
    for (const auto& surface : owner.surfaces) {
        if (surface.get() == candidate) {
            return candidate;
        }
    }
    return nullptr;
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

    // A PASS THAT SAMPLES A TARGET READS ITS IMAGES, and a target's "sampled vs attachment" layout is per-frame state:
    // the sampler takes the same claim the drawer does (R5's other half). A conflict skips THIS pass and says so once
    // per (target, episode), exactly like a drawing conflict - and it says the same sentence for a frame and a
    // preparation, because the repair is the same and the code names which fact it was.
    const auto claim_sampled = [&](const RenderTarget* const sampled) -> bool {
        if (sampled == nullptr || claims.claim(sampled)) {
            return true;
        }
        if (claim_conflicts.insert(sampled).second) {
            owner.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                          DiagnosticCategory::UnsupportedRequest,
                                          u8"vk.target.claim_conflict",
                                          u8"vk: a pass samples a target another frame driver is drawing into right now; "
                                          u8"the pass was skipped - drive the other engine on another target, or wait "
                                          u8"for its frame to finish"));
        }
        recording.claim_refused = true;
        recording.refused_pass  = true;
        return false;
    };
    const auto claim_pass_samples = [&](const PassDraw& draw, const FrameDescription::Pass& entry) -> bool {
        bool every = true;
        for (const DrawPacket& description : draw.packets) {
            if (description.kind == vn::graphics::DrawKind::Fullscreen && !claim_sampled(description.source)) {
                every = false;
            }
        }
        for (const ImageSource& input : entry.inputs) {
            if (!claim_sampled(input.target)) {
                every = false;
            }
        }
        return every;
    };
    // THE WINDOW'S OWN SENTENCE, in ONE place (see WindowTarget::presentationState): the three states mean three
    // different things with three different repairs, so the report names which one stopped the pass instead of accusing
    // the host of a presenter it never named (review 19 `Z14`).
    const auto report_window_state = [this](const WindowTarget& target) {
        const WindowTarget::PresentationState state = target.presentationState();
        owner.report(deviceDiagnostic(DiagnosticSeverity::Warning,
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
    };

    for (const FrameDescription::Pass& entry : frame.passes) {
        if (entry.pass == nullptr) {
            continue; // the SDK's rule: an entry that names no pass is nothing to run (see RenderFrameExecutor)
        }
        if (!entry.draw.has_value()) {
            continue; // a pass that issued nothing: the scope opens and closes, nothing to record
        }
        const PassDraw& draw = *entry.draw;

        // WHAT THE FRAME'S SHAPE RECORDS (see FrameCounters): a scope enters the plan when it has an effect - it drew
        // something, or it announced a clear (a clear is the pass' own load-op, so a clear-only pass is a real pass
        // with no draws). The reference recorder states the same rule, which is what makes the two reports comparable;
        // ONLY A RECORDED FRAME COUNTS, because a warm-up reports the shape it read from the frame itself.
        std::uint64_t packets = 0U;
        std::uint64_t draws   = 0U;
        for (const DrawPacket& description : draw.packets) {
            packets += vn::graphics::packetDraws(description) ? 1U : 0U;
            draws += vn::graphics::drawItemsOf(description);
        }
        const bool has_effect = vn::graphics::passHasEffect(draw);
        const auto count_pass = [&recording, mode, packets, draws, has_effect]() {
            if (mode != PassMode::Record || !has_effect) {
                return;
            }
            ++recording.counters.passes;
            recording.counters.draw_packets += packets;
            recording.counters.draws += draws;
        };

        if (draw.target == nullptr) {
            // ONE QUESTION, THREE ANSWERS (`G4`, review 19 Z14): "no presenter this device handed out", "the presenter
            // has no live swapchain" and "the presenter is fine" used to be two answers, and the second was reported as
            // the first - so a host whose own window lost its chain was told it had passed a foreign presenter.
            if (recording.window == nullptr) {
                if (owner.window_reports.presenter.shouldReport()) {
                    owner.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                                  DiagnosticCategory::UnsupportedRequest,
                                                  u8"vk.window.presenter_missing",
                                                  u8"vk: a window pass names no presenter this device handed out; it was left out"));
                }
                recording.refused_pass = true;
                continue;
            }
            // THE WALK ASKS THE QUESTION ITS MODE NEEDS, AND NEITHER ONE IS "DOES A CHAIN EXIST?" (`G1`, review 20
            // `Z23`). `ready()` answers whether a chain exists RIGHT NOW, and this backend's rebuild destroys the old
            // chain before it builds the new one - so a rebuild that failed (a zero extent, a refused
            // `vkCreateSwapchainKHR`, a refused depth-image allocation) leaves an attached target with no chain. Asked
            // as a guard here, that fact ended the window for the session: the only call that could repair it - the
            // acquire that rebuilds - never ran.
            //   - A RECORDED FRAME needs an IMAGE, and `acquire` is the verb that gets one, including building the
            //     chain the target owes: it is asked FIRST, and once per frame.
            //   - A WARM-UP acquires nothing (`P11`), so it asks the chain: preparing a pass against one that does not
            //     exist has nothing to prepare.
            if (mode != PassMode::Record && !recording.window->ready()) {
                if (owner.window_reports.not_ready.shouldReport()) {
                    report_window_state(*recording.window);
                }
                recording.refused_pass = true;
                continue;
            }
            if (mode == PassMode::Record && !recording.window_acquired) {
                vn::String why;
                if (!recording.window->acquire(&why)) {
                    if (recording.window->deviceLost()) {
                        // The frame is over: nothing can run on a lost device, so the walk stops here instead of
                        // letting every later pass build against it. The sentence is reported once (see
                        // noteDeviceLost), and Lost is the outcome the host acts on.
                        (void)owner.noteDeviceLost(VK_ERROR_DEVICE_LOST, "vkAcquireNextImageKHR");
                        return PassWalk::DeviceLost;
                    }
                    const WindowTarget::PresentationState state = recording.window->presentationState();
                    if (state == WindowTarget::PresentationState::Detached || state == WindowTarget::PresentationState::NotAttached) {
                        // THE WINDOW IS NOT A PLACE TO PRESENT: its own state is the answer, and the acquire's sentence
                        // would only repeat it (review 19 `Z14`).
                        if (owner.window_reports.not_ready.shouldReport()) {
                            report_window_state(*recording.window);
                        }
                    }
                    else if (owner.window_reports.acquire.shouldReport()) {
                        // AN IMAGE THIS FRAME COULD NOT HAVE, with the cause the target itself reported: a chain that
                        // exists but handed none out (a timeout, a surface error), or a rebuild that failed and named
                        // the allocation it was refused.
                        owner.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                                      DiagnosticCategory::UnsupportedRequest,
                                                      u8"vk.window.acquire_failed",
                                                      why.empty() ? vn::String(u8"vk: the window's next image could not be acquired") : std::move(why)));
                    }
                    recording.window_refused = true;
                    recording.refused_pass   = true;
                    continue;
                }
                owner.window_reports.acquire.rearm(); // the image arrived: this episode is over
                // THE PROMISE AND THE HOLD, TWO FACTS (see FrameRecording::picture_owed): taking the image commits this
                // frame to a present, and that answer survives the give-back every failure path below performs.
                recording.window_acquired = true;
                recording.picture_owed    = true;
            }
            if (mode == PassMode::Record && !recording.window_acquired) {
                // A LATER WINDOW PASS IN A FRAME WHOSE ACQUIRE ALREADY FAILED: the refusal was reported once, and there
                // is still no image to draw into.
                recording.refused_pass = true;
                continue;
            }
            // THIS PASS FOUND A PRESENTER IT CAN DRAW INTO: the two episodes that name the ways it could not are over
            // (see ReportOnce - a condition is re-armed where it ends, not at shutdown).
            owner.window_reports.presenter.rearm();
            owner.window_reports.not_ready.rearm();
            if (!claim_pass_samples(draw, entry)) {
                continue;
            }
            count_pass();
            FrameHead::Pass& pass_head = head.beginPass(draw.packets.size());
            pass_head.entry            = &entry;
            pass_head.draw             = &draw;
            pass_head.target           = PassTarget::forWindow(*recording.window);
            continue;
        }
        // ONE DRIVER AT A TIME, ONE FRAME AT A TIME (see TargetTable): the claim is taken BEFORE the attachments are
        // built, because rebuilding a target is the claim holder's verb (`R5`). A lost claim skips THIS pass - the rest
        // of the frame still runs (`G7`) - and says so once per (target, episode).
        if (!claims.claim(draw.target)) {
            if (claim_conflicts.insert(draw.target).second) {
                owner.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.target.claim_conflict",
                                              u8"vk: a pass named a target another frame driver is drawing into right "
                                              u8"now; the pass was skipped - drive the other engine on another target, "
                                              u8"or wait for its frame to finish"));
            }
            recording.claim_refused = true;
            recording.refused_pass  = true; // the "nothing I can run" sentence would be the same fact twice
            continue;
        }
        if (!claim_pass_samples(draw, entry)) {
            continue;
        }
        // THE DEPTH THIS PASS ATTACHES MAY BELONG TO ANOTHER TARGET (RenderTarget::shareDepth). Claiming only the
        // borrower would let two drivers write ONE image - the lender's depth - with two submissions at once, and would
        // let both write that image's ONE layout record from two threads. The borrow edge is therefore a claim on the
        // LENDER, and a contended lender skips this pass exactly like a contended target (`G10`). A WARM-UP TAKES THE
        // SAME CLAIMS: a build that reads a lender's view without holding the lender is exactly the drift this one
        // walker exists to prevent.
        if (const vn::rptr<RenderTarget> lender = draw.target->depthSource(); lender != nullptr && !claims.claim(lender)) {
            if (claim_conflicts.insert(lender).second) {
                owner.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.target.claim_conflict",
                                              u8"vk: a pass draws against a depth another frame driver is drawing into "
                                              u8"right now; the pass was skipped - drive the other engine on another "
                                              u8"target, or wait for its frame to finish"));
            }
            recording.claim_refused = true;
            recording.refused_pass  = true;
            continue;
        }
        // ONE CALL, ONE ANSWER, AND THE HANDLE KEEPS IT (see TargetTable::ensure and PassTarget::forTarget): the
        // record the build left behind is what this pass draws into, and the handle shares ownership of it, so a
        // release announced while the frame records - which does not wait for it (R6) - can park that record but
        // cannot take it away from a frame that has already resolved it.
        std::shared_ptr<TargetObjects> claimed_record = owner.target_table.ensure(*draw.target);
        if (claimed_record == nullptr) {
            recording.refused_pass = true;
            continue;
        }
        count_pass();
        FrameHead::Pass& pass_head = head.beginPass(draw.packets.size());
        pass_head.entry            = &entry;
        pass_head.draw             = &draw;
        pass_head.target           = PassTarget::forTarget(std::move(claimed_record));
    }

    // THE FRAME'S LAST WRITER OF EACH TARGET (review 41 V1; see `resolvesSampleBuffers`). A multisampled target's sample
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

    // THE FRAME'S READ SET IS RESOLVED WITH ITS WRITE SET (`K7`, review 9): which record each full-screen packet samples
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
            const std::shared_ptr<TargetObjects> source = owner.target_table.lookup(description.source);
            if (source == nullptr || !source->built()) {
                continue;
            }
            pass_head.sources[index] = source;
        }
        if (pass_head.entry != nullptr) {
            (void)owner.resolveShadowSource(pass_head.entry->inputs, recording.lent_depths, pass_head.shadow_map, pass_head.shadow);
        }
    }
}

void FrameDriver::resolveFrameHead(FrameHead& head, FrameBuilds& frame_builds) noexcept
{
    // ─── THE FRAME HEAD: EVERY CACHE CONSULTATION HAPPENS HERE ───────────────────────────────────────────────────
    // One hold of the cache's lock answers what this frame draws with - programs, streams, pipelines and every texture
    // upload - and the recording uses only those values (see ContentLock::Lock). A release another thread announces
    // while this frame records therefore cannot change what the frame already resolved, and the recording path takes no
    // lock at all (S6c; T3).
    const ContentLock::Lock cache_lock = owner.caches.lock();
    // THE DEFAULT PROGRAM IS A VALUE FOR THIS RESOLUTION (see program_mutex): a host may announce another one while
    // this runs, and a head that read the field twice could compile two variants of one answer.
    vn::sptr<const vn::graphics::ShaderProgramDescription> head_program;
    {
        const std::lock_guard<std::mutex> program_held(program_mutex);
        head_program = default_program;
    }
    for (FrameHead::Pass& pass_head : head.passes()) {
        const PassDraw& pass_draw = *pass_head.draw;
        for (std::size_t packet_index = 0; packet_index < pass_draw.packets.size(); ++packet_index) {
            const DrawPacket&  description = pass_draw.packets[packet_index];
            FrameHead::Packet& packet      = pass_head.packets[packet_index];
            if (description.kind == vn::graphics::DrawKind::Fullscreen) {
                packet.plans.resize(1U);
                FrameHead::DrawPlan& plan = packet.plans.front();
                (void)planner.planFullscreen(description, pass_draw, pass_head.target.compatibility(), plan, packet.refusal, cache_lock, frame_builds);
                // The destination's stand-in and shadow sampler: a full-screen draw samples the target it names, so its
                // slots are the source's views (assembled where the source is), not a material's.
                planner.resolveTextures(nullptr, commands, head, plan, packet.refusal, cache_lock, uploadBatch(), frame_builds, &barrier_tally);
                // AND THE PASS' DECLARED IMPORTS: the textures its input list names are uploaded here (a copy may not be
                // recorded inside a rendering instance) and resolved into `plan.imports`; the recorder places them
                // after the source's picture set, which is a fact only it holds (see ContentDraw::recordFullscreen).
                if (pass_head.entry != nullptr) {
                    planner
                        .resolveImports(pass_head.entry->inputs, commands, head, plan, packet.refusal, cache_lock, uploadBatch(), frame_builds, &barrier_tally);
                }
                continue;
            }
            if (description.commands == nullptr) {
                continue;
            }
            packet.plans.resize(description.commands->size());
            for (std::size_t command_index = 0; command_index < description.commands->size(); ++command_index) {
                FrameHead::DrawPlan& plan = packet.plans[command_index];
                if (!planner.planCommand((*description.commands)[command_index],
                                         pass_draw,
                                         head_program,
                                         pass_head.target.compatibility(),
                                         plan,
                                         packet.refusal,
                                         cache_lock,
                                         frame_builds))
                {
                    continue; // the plan stays empty and `record` skips exactly this command
                }
                planner.resolveTextures(plan.material, commands, head, plan, packet.refusal, cache_lock, uploadBatch(), frame_builds, &barrier_tally);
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
    const vn::graphics::FrameGate::Exclusive frame_lease = frames.enterExclusive();
    if (!frame_lease) {
        if (frame_reentry_report.shouldReport()) {
            owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::PassProtocolViolation,
                                          u8"vk.session.frame_reentry",
                                          u8"vk: a frame was started from the thread that is already driving one (a hook "
                                          u8"or a sink drove another engine); this frame was refused - a device drives "
                                          u8"one frame at a time, so drive the second engine from another thread or after "
                                          u8"waitForFrame"));
        }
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
    std::optional<vn::graphics::FrameGate::Shared>    offscreen_body;
    std::optional<vn::graphics::FrameGate::Exclusive> window_body;
    if (present_to != nullptr) {
        window_body.emplace(owner.body_gate.enterExclusive());
    }
    else {
        offscreen_body.emplace(owner.body_gate.enterShared());
    }
    const bool body_entered = present_to != nullptr ? static_cast<bool>(*window_body) : static_cast<bool>(*offscreen_body);
    if (!body_entered) {
        if (frame_reentry_report.shouldReport()) {
            owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::PassProtocolViolation,
                                          u8"vk.session.frame_reentry",
                                          u8"vk: a frame was started from a thread that is already inside a frame of this "
                                          u8"device (a hook or a sink drove another engine); this frame was refused - a "
                                          u8"thread drives one frame at a time"));
        }
        return PresentOutcome::Refused;
    }

    // THE WINDOW A `Probe` DEVICE OWNS IS PUMPED AT THE PRESENTING FRAME'S START (see the class note): the module
    // starts no thread and no loop, so the party that owns the window delivers what the platform queued - and only a
    // frame that presents has a reason to. A close request is acted on there, after the platform's dispatch returned.
    if (present_to != nullptr) {
        owner.pumpOwnWindow();
    }

    if (!(owner.device != VK_NULL_HANDLE && !owner.device_lost)) {
        if (owner.device_lost) {
            // The one loss report already said why and what to do (see noteDeviceLost): a frame asked after it is
            // skipped without touching the device, not re-explained per frame. A frame that expected a window still
            // says its picture did not arrive - Lost is the outcome a host acts on.
            return present_to != nullptr ? PresentOutcome::Lost : PresentOutcome::Skipped;
        }
        owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::SubmissionFailed,
                                      u8"vk.session.not_initialized",
                                      u8"vk: a frame was handed to a device that is not up"));
        return PresentOutcome::Skipped;
    }

    // THE FRAME'S BOOKS OPEN HERE AND CLOSE ON EVERY EXIT (see closeFrameBooks): the report always describes the
    // frame that just ended - an empty one included - and the upload numbers are this frame's own delta.
    const vn::graphics::FrameToken frame_token = owner.beginFrame();
    FrameTokenCloser               frame_close{ owner, frame_token };
    const ContentTotals            before = owner.contentNumbers();
    // A FRAME'S DEVICE TIME STARTS DISENGAGED (see FrameTiming): only a reading of this frame's own pair may engage it,
    // so a frame that never reached the queue - or reached it and did not finish - answers "not measured" instead of
    // the previous frame's number. Stated at the START rather than on the failure path because every exit has to answer
    // the same way, and one statement true before all of them makes that true by construction (review 19 `Z20`).
    books.timing.reset();

    // the frame's counters live in its recording value (see FrameRecording): the books read them when the frame ends.
    struct BooksCloser {
        FrameDriver*                 session;
        const ContentTotals&         before;
        vn::graphics::FrameCounters& counters;

        ~BooksCloser()
        {
            session->closeFrameBooks(before, counters);
        }
    } books_closer{ this, before, recording.counters };

    // THIS FRAME'S ADMISSIONS (F4): the geometries it resolves are asked of the DEVICE's residence table in this
    // driver's name, a build it wins is PUBLISHED below once the fence says the fill is provably complete, and a
    // competitor's temporary copy dies with this object (see FrameBuilds). The book is this driver's
    // and is reused: `begin()` keeps its memo and lists, and the guard clears them on every return.
    frame_builds.begin(clock_window);

    struct FrameBuildsCloser {
        FrameBuilds& builds;

        ~FrameBuildsCloser()
        {
            builds.clear();
        }
    } builds_closer{ frame_builds };

    // THE PASSES THIS FRAME WILL RUN ARE CLAIMED BY ONE WALKER, SHARED WITH THE WARM-UP (see claimPasses): "which
    // passes can this device run, and which claims does each take" has ONE answer, so a warm-up cannot miss a claim a
    // frame must take - or build what a frame would not run (`G1` / `G5`).
    frame_head.beginFrame(frame.passes.size());
    recording.clear();

    // THE FRAME'S HOLD ON ITS TARGETS ENDS WITH THE FRAME (see PassTarget and FrameHead::Pass): the pass slots keep the
    // records this frame draws into AND the ones it reads (its full-screen sources, its shadow map), and the park's turn
    // runs at a frame end - dropping them here (on every return below) is what lets that turn destroy a released target
    // instead of carrying it a whole frame longer.
    struct FrameHoldCloser {
        FrameHead&      head;
        FrameRecording& recording;

        ~FrameHoldCloser()
        {
            head.clear();
            recording.clearMovedLayouts();
        }
    } hold_closer{ frame_head, recording };

    // THIS FRAME'S TARGET CLAIMS: one set, and its destructor is the ONE release point every early return below
    // passes through (`P3`).
    TargetTable::Claims target_claims = owner.target_table.claim(clock_window);
    switch (claimPasses(frame, resolvePresenter(present_to), PassMode::Record, target_claims, frame_head, recording)) {
    case PassWalk::DeviceLost:
        // The one loss report already said why (see noteDeviceLost): nothing can run on a lost device.
        return PresentOutcome::Lost;
    case PassWalk::Nothing:
        if (!recording.refused_pass && no_targets_report.shouldReport()) {
            owner.report(deviceDiagnostic(DiagnosticSeverity::Info,
                                          DiagnosticCategory::UnsupportedRequest,
                                          contentRefusalCode(ContentRefusalCause::NoRunnablePass),
                                          u8"vk: the frame had no pass this backend can run (off-screen targets and host windows are "
                                          u8"served); nothing was submitted"));
        }
        // THE WALK RETURNED THE WINDOW'S IMAGE AND WITHDREW THE PROMISE (see claimPasses): a frame that claims no pass
        // has nothing to present, so the answer is `Skipped` - and it is read from the promise like every other
        // frame-level answer after the acquire, so the two cannot disagree.
        return recording.unrunOutcome();
    case PassWalk::Ready: break;
    }
    no_targets_report.rearm(); // a pass ran: the "nothing I can run" episode is over
    if (!recording.claim_refused) {
        claim_conflicts.clear(); // no pass lost its target this frame: the conflict episode is over
    }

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
    if (owner.device_table.vkBeginCommandBuffer(commands, &begin) != VK_SUCCESS) {
        owner.report(
            deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::SubmissionFailed, u8"vk.frame.begin_failed", u8"vk: vkBeginCommandBuffer failed"));
        recording.giveBackWindowImage();
        return recording.unrunOutcome();
    }

    // A FRAME AND EVERY PASS IN IT ARE NAMED TO A CAPTURE TOOL (see Device::debugMarkers and DeviceCore::beginLabel):
    // without labels a RenderDoc/NSight frame is one anonymous command stream, and every name needed is already here
    // (the frame's own pass names). The frame's region opens here, so the head's texture uploads are inside it too.
    constexpr float kFrameLabelColor[4]{ 0.28F, 0.47F, 0.86F, 1.0F };
    recording.frame_labelled = owner.beginLabel(commands, u8"vk frame", kFrameLabelColor);
    if (recording.frame_labelled) {
        ++debug_labels;
    }

    // THE DEVICE CLOCK OPENS HERE (see FrameTiming): the reset is legal outside a rendering instance, which is where this
    // is, and the pair is closed before the buffer ends below. SAMPLED, not every frame (see kTimestampSampleFrames).
    ++clock_frames;
    const bool sample_clock        = timestamps && (clock_frames % kTimestampSampleFrames) == 1U;
    // ONE QUERY PER PASS BOUNDARY, beside the frame's own pair (see PassTiming): a boundary is the END of a pass and it
    // is written at `ALL_COMMANDS`, because a timestamp answers "when did everything before it finish" - a boundary that
    // does not wait (the 1.0 `TOP_OF_PIPE` habit) measures when the command processor ARRIVED, which is not what a pass
    // spent. A frame that needs more than the pool holds recreates it here, which is legal because no command buffer is
    // in flight; a device that cannot grow it keeps the frame's own clock and answers no attribution.
    const std::uint32_t pass_count = static_cast<std::uint32_t>(frame_head.passes().size());
    recording.query_count          = 2U + pass_count;
    recording.per_pass_clock       = sample_clock && ensureTimestampQueries(recording.query_count);
    if (recording.per_pass_clock) {
        owner.device_table.vkCmdResetQueryPool(commands, timestamp_pool, 0U, recording.query_count);
        // THE FRAME'S START takes no wait (every earlier command of this buffer is about to be recorded), which is what
        // `TOP_OF_PIPE` means for a timestamp - `NONE` would be the same statement spelled for a barrier.
        owner.device_table.vkCmdWriteTimestamp2(commands, kFrameClockStartStage, timestamp_pool, 0U);
    }

    // THE RING'S CURSOR RESTARTS HERE; THE SET CACHE DOES NOT (see FrameScratch::beginFrame): the previous frame's
    // submission is complete by now (the device submits synchronously), but a CACHED descriptor set has to outlive the
    // frame that built it - the pool is never reset, entries are freed one at a time and swept after many frames
    // (`N1`). What restarts is the uniform ring's write cursor, not the pool.
    scratch.beginFrame();
    // AND A NEW COMMAND BUFFER HOLDS NO STATE (see ContentDraw::beginFrame): the recorder's shadow of what is already
    // stated starts empty, so the first draw of every frame states its own.
    recorder.beginFrame();
    // The pass count was taken from the frame's shape above (a pass whose draws were all skipped is still a pass
    // that ran); what the loop below adds is the draw packets this backend actually recorded.

    // THE HEAD RESOLVES EVERY PLAN AND RECORDS EVERY UPLOAD (see resolveFrameHead): one hold of the cache lock, and the
    // recording below uses only the values it produced - so it takes no lock and names no cache entry.
    resolveFrameHead(frame_head, frame_builds);

    // THE RECORDS THIS FRAME MOVED ON ANOTHER TARGET (a sampled source's picture, a shadow map's picture): what a frame
    // that never reaches the queue has to put back (see rewindUnrunFrame below). It is the DRIVER's storage and only
    // `clear()`ed per frame, for the same reason `FrameHead`'s slots are (see FrameRecording) - a steady frame allocates
    // nothing here.
    std::vector<MovedLayout>& moved_layouts = recording.moved_layouts;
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
    const auto rewindUnrunFrame             = [&]() {
        for (const FrameHead::Pass& item : frame_head.passes()) {
            // A WINDOW PASS OWES NOTHING HERE: its image is given back below, and the next acquire states its own
            // starting layout (see PassTarget::rewind).
            item.target.rewind();
        }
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
        recording.giveBackWindowImage();
    };
    const std::span<const FrameHead::Pass> passes = frame_head.passes();
    constexpr float                        kPassLabelColor[4]{ 0.62F, 0.62F, 0.62F, 1.0F };
    for (std::size_t pass_index = 0; pass_index < passes.size(); ++pass_index) {
        const FrameHead::Pass& pass_run = passes[pass_index];
        const PassDraw&        draw     = *pass_run.draw;
        // THE PASS' REGION OPENS BEFORE ITS ENTRY BARRIERS and closes after its instance: a capture tool then shows
        // exactly what the pass caused, which is the same split the clock reports (see PassTiming).
        const bool pass_labelled =
            pass_run.entry != nullptr && pass_run.entry->pass != nullptr && owner.beginLabel(commands, pass_run.entry->pass->name().c_str(), kPassLabelColor);
        if (pass_labelled) {
            ++debug_labels;
        }
        // THE PASS' TEXTURE UPLOADS ALREADY RAN, at the frame head, on this same command buffer (see above): an upload
        // records image barriers and copies, neither legal inside a rendering instance - which is why the head runs
        // before the first pass begins. Nothing here consults the caches.

        // A SOURCE A FULL-SCREEN DRAW SAMPLES is about to be read: transition it to SHADER_READ_ONLY now, where an image
        // barrier is unambiguously allowed (before any rendering instance begins). ONE SOURCE, ONE DEPENDENCY: its
        // pictures move together (`BarrierBatch`), so a pass sampling a four-attachment G-buffer states one command
        // rather than four - and every record it writes stays in step with the barrier that moves it.
        for (std::size_t draw_index = 0; draw_index < draw.packets.size(); ++draw_index) {
            // THE RECORD IS THE CLAIM'S, NOT A LOOKUP (`K7`, review 9): `resolveReadSet` resolved it with the write set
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
            BarrierBatch                                            sampled_batch(owner.device_table, commands, sampled_moves, &barrier_tally);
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
                    (void)sampled.transitionDepthPicture(owner.device_table, commands, ImageLayout::ShaderReadOnly, &barrier_tally);
                }
            }
        }

        // THE SHADOW MAP THIS PASS SAMPLES: the CLAIM resolved it (see resolveShadowSource) and the pass slot keeps the
        // record, so what is left here is the one command it needs - the picture moves to SHADER_READ_ONLY before the
        // pass begins, because a barrier is not legal inside a rendering instance. IT IS THE PICTURE that moves: on a
        // multisampled map that is the resolved depth image, which is also the only one a shader may sample.
        ContentDraw::ShadowSource shadow = pass_run.shadow;
        if (pass_run.shadow_map != nullptr) {
            TargetObjects&    sampled  = *pass_run.shadow_map;
            const ImageLayout previous = sampled.depthPictureLayout();
            if (previous != ImageLayout::ShaderReadOnly) {
                // THE REWIND LOG (see rewindUnrunFrame): this picture belongs to ANOTHER target, so a frame that never
                // reaches the queue has to put the record back exactly - not to `Undefined`, which would discard a
                // picture an earlier frame wrote.
                moved_layouts.push_back(MovedLayout{ &sampled, 0U, true, previous });
                (void)sampled.transitionDepthPicture(owner.device_table, commands, ImageLayout::ShaderReadOnly, &barrier_tally);
            }
        }

        // WHAT THIS PASS LOADS AND CLEARS: ONE RULE, ONE HOME (see DynamicRendering::resolveAttachmentOps). The only input that
        // differs between the two kinds of target is "does this set already hold a picture to keep": an off-screen set
        // answers from its own record, and a window from what THIS frame has already written into the acquired image (its
        // content before that belongs to the presentation engine, not to the host).
        std::array<ResolvedAttachment, kMaxColorAttachments> color_ops{};
        const PassTarget&                                    target   = pass_run.target;
        const bool                                           preserve = target.isWindow() ? recording.window_written : target.holdsPicture();
        const PassAttachmentOps                              load =
            resolveAttachmentOps(preserve, draw.attachment_policy.has_value() ? &*draw.attachment_policy : nullptr, color_ops, target.colorCount());

        // A BORROWED DEPTH'S LAYOUT RECORD BELONGS TO THE LENDER, and `target.begin` writes it to DepthAttachment:
        // log the lender's previous value BEFORE the pass opens, so a frame that never reaches the queue puts it back
        // exactly (see rewindUnrunFrame). The borrower's own reset cannot do it: the record is not its own.
        if (TargetObjects* const lender = target.borrowedDepthLender(); lender != nullptr) {
            const ImageLayout previous = lender->depthPictureLayout();
            if (previous != ImageLayout::DepthAttachment) {
                moved_layouts.push_back(MovedLayout{ lender, 0U, true, previous });
            }
        }
        // THE SET OWNS THE TRANSITIONS AND THE INSTANCE (see PassTarget::begin): the layouts each attachment is in are the
        // owner's bookkeeping, so the recorder cannot disagree with them.
        target.begin(owner.device_table, commands, load, &barrier_tally);
        if (target.isWindow()) {
            recording.window_written = true; // from here on, a later window pass keeps what this one draws
        }
        // WHAT THIS PASS RECORDS WITH (see DrawScope): the command buffer, its rectangle, the frame's head and the map it
        // samples - stated once per pass instead of once per draw.
        const ContentDraw::DrawScope scope = ContentDraw::DrawScope::forPass(commands, target.extent(), frame_head, shadow, draw);
        // WHAT THIS PASS DRAWS: the frame head's plans and resolved bindings, in the draw packet's own order. Every
        // command inside a packet becomes one GPU draw (M3: the plan selected the pipeline, one `DrawItem` = one
        // indexed draw). The frame's DRAWING-CALL count was taken from the frame's shape above - a packet is the
        // description, not its commands.
        const FrameHead::Pass& pass_head   = passes[pass_index];
        // THE LIGHT OVERFLOW IS REPORTED WHERE THE BLOCK IS PACKED (see ContentDraw::LightCounts): the recorder
        // answers how many announced typed lights the block carries, and a draw that leaves one out says so ONCE per
        // episode - the promise `LightAbi.hpp`'s `kMaxLights` note makes. It does not set `content_refused`: the draw
        // itself was recorded, and a persistent overflow must not keep the refusal episode open.
        const auto report_dropped_lights   = [this](const ContentDraw::LightCounts& lights) {
            if (!lights.dropsAny()) {
                return;
            }
            recording.lights_dropped = true;
            if (!lights_report.shouldReport()) {
                return;
            }
            owner.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                          DiagnosticCategory::ChannelIgnored,
                                          u8"vk.content.lights_ignored",
                                          vn::String(u8"vk: the light block carries ") + vn::String::number(lights.represented) + vn::String(u8" of the ") +
                                              vn::String::number(lights.announced) + vn::String(u8" typed lights this draw announced (it has ") +
                                              vn::String::number(vn::graphics::kMaxLights) + vn::String(u8" slots); the rest light nothing")));
        };
        for (std::size_t packet_index = 0; packet_index < draw.packets.size(); ++packet_index) {
            const DrawPacket&        description = draw.packets[packet_index];
            const FrameHead::Packet& packet      = pass_head.packets[packet_index];
            // THE HEAD'S REFUSAL IS REPORTED WHERE THE DRAW IS (see planCommand): the code travels with the sentence
            // instead of being guessed at the sink, and a packet whose later commands DID resolve still records them.
            if (packet.refusal.isRefused()) {
                recording.content_refused = true;
                if (content_report.shouldReport()) {
                    owner.report(deviceDiagnostic(DiagnosticSeverity::Warning, packet.refusal.category(), packet.refusal.code(), packet.refusal.message()));
                }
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
                    source.views = source_entry->color_views;
                    // THE DEPTH PICTURE IS PART OF THE SOURCE'S PICTURE SET (see `ImageSource`: "every colour
                    // attachment, plus its depth while that one is sampleable"), and it takes the binding right after
                    // the colour attachments - when the ABI has a slot left for it (see kFullscreenSamplerBindings).
                    // A borrower's `depthPictureView()` is null (the lender owns that picture), so a borrowed depth
                    // is never bound here. `desc.sampled_depth` is the host's declaration: a single-sampled depth
                    // declared unread still owns an attachment image but is not a sampleable picture (see
                    // RenderTarget::setDepthPromotion), so it is not bound either.
                    if (source_entry->desc.sampled_depth && source_entry->color_views.size() < detail::kFullscreenSamplerBindings) {
                        source.depth_view = source_entry->depthPictureView();
                    }
                }
                recorder.recordFullscreen(scope, description, packet.plans.front(), source, &refusal, &lights);
            }
            else {
                recorder.record(scope, description, packet.plans, &refusal, &lights);
            }
            report_dropped_lights(lights);
            if (refusal.isRefused()) {
                recording.content_refused = true;
                if (content_report.shouldReport()) {
                    // THE CAUSE WAS NAMED WHERE IT WAS KNOWN (see ContentRefusal), so this report FORWARDS the value the
                    // recorder built - the code travels with the sentence instead of being guessed at the sink.
                    const vn::graphics::RenderDiagnostic diagnostic =
                        deviceDiagnostic(DiagnosticSeverity::Warning, refusal.category(), refusal.code(), refusal.message());
                    owner.report(diagnostic);
                }
            }
        }
        // THE PASS ENDS: the attachments stay in the rendering layout and the set's own record says so (see beginPass).
        target.end(owner.device_table, commands);
        // THE PASS' BOUNDARY, written AFTER it: `ALL_COMMANDS` waits for the pass' own work, so segment i is
        // `boundary i - boundary i-1` (the frame's start for the first pass). The transitions and uploads a pass asks
        // for are recorded before this point, so they are billed to the pass that asked (see PassTiming and C13).
        if (recording.per_pass_clock) {
            owner.device_table.vkCmdWriteTimestamp2(commands, kPassClockBoundaryStage, timestamp_pool, 2U + static_cast<std::uint32_t>(pass_index));
        }
        if (pass_labelled) {
            owner.endLabel(commands);
        }
    }
    if (!recording.content_refused) {
        content_report.rearm(); // every draw the frame named was recorded: the episode is over
    }
    if (!recording.lights_dropped) {
        lights_report.rearm(); // every draw's lights fit the block: the light-overflow episode is over
    }

    // THE PRESENT TRANSITION, after the window's last pass and before the command buffer ends: every window pass
    // stores into COLOR_ATTACHMENT_OPTIMAL, and vkQueuePresentKHR reads PRESENT_SRC_KHR.
    if (recording.window_acquired && recording.window != nullptr) {
        recording.window->recordPresentTransition(commands);
    }

    if (recording.per_pass_clock) {
        // THE FRAME'S END waits for everything, like every other boundary: what follows the last pass (the present
        // transition, the frame's own tail) belongs to no pass - the honest split, because no pass asked for it.
        owner.device_table.vkCmdWriteTimestamp2(commands, kPassClockBoundaryStage, timestamp_pool, 1U);
    }
    if (recording.frame_labelled) {
        owner.endLabel(commands);
    }

    if (owner.device_table.vkEndCommandBuffer(commands) != VK_SUCCESS) {
        owner.report(
            deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::SubmissionFailed, u8"vk.frame.end_failed", u8"vk: vkEndCommandBuffer failed"));
        // NOTHING WAS SUBMITTED, SO NOTHING MOVED: the records this pass walk advanced are put back (see the lambdas
        // above), and the acquired window image is given back rather than left signalled and unpresented. The command
        // buffer stays this driver's - the next frame's begin resets it. The picture this frame promised did not
        // arrive, and its answer says so (see FrameRecording::unrunOutcome).
        rewindUnrunFrame();
        owner.caches.endFrame(uploadBatch(), false);
        return recording.unrunOutcome();
    }

    // THE SUBMISSION IS THE 1.3 FORM, like every other queue-shaped statement this backend makes (see §2.7): the wait
    // stage travels ON the semaphore, so no 1.0 `VkPipelineStageFlags` is paired with a 1.3 command buffer.
    VkCommandBufferSubmitInfo command_info{};
    command_info.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command_info.commandBuffer = commands;

    // THE WINDOW'S SEMAPHORES: the acquire signalled image_available, the submit waits on it and signals
    // render_finished, and the present waits on that. One frame at a time (the device waits on its fence below), so
    // one pair per window target is enough.
    VkSemaphoreSubmitInfo wait_info{};
    VkSemaphoreSubmitInfo signal_info{};
    if (recording.window_acquired) {
        wait_info.sType       = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        wait_info.semaphore   = recording.window->imageAvailableSemaphore();
        wait_info.stageMask   = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        signal_info.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signal_info.semaphore = recording.window->renderFinishedSemaphore();
        // A signal's stage mask is not consulted (only a wait's is), but it must be a valid value.
        signal_info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    }

    VkSubmitInfo2 submit{};
    submit.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1U;
    submit.pCommandBufferInfos    = &command_info;
    if (recording.window_acquired) {
        submit.waitSemaphoreInfoCount   = 1U;
        submit.pWaitSemaphoreInfos      = &wait_info;
        submit.signalSemaphoreInfoCount = 1U;
        submit.pSignalSemaphoreInfos    = &signal_info;
    }

    std::uint64_t  submission{ 0 };
    const VkResult submit_result = [&]() {
        // THE QUEUE IS EXTERNALLY SYNCHRONIZED (see DeviceCore::queue_submit): another driver may be submitting on its
        // own thread right now, and the lock is taken for the driver call only - the fence wait below stays outside it.
        const std::lock_guard<std::mutex> submit_held(owner.queue_submit);
        if (owner.takeSubmitRefusal()) {
            return VK_ERROR_OUT_OF_HOST_MEMORY; // the test door (see Device::refuseNextSubmit): a failure, not a loss
        }
        // THE SUBMISSION'S NUMBER, taken where the queue is handed the buffer (see DeviceClock): inside this lock the
        // numbers follow the order the queue sees, which is what makes "every submission up to N is complete" true.
        submission = owner.noteSubmission();
        return owner.device_table.vkQueueSubmit2(owner.queue, 1U, &submit, completion);
    }();
    const bool submitted = submit_result == VK_SUCCESS;
    if (submitted) {
        ++books.progress.submitted;
        frame_close.submitted = true;
    }
    else if (submission != 0) {
        // THE QUEUE NEVER TOOK IT, so nothing the command buffer named will ever execute: the number is proven at
        // once, or the device's watermark would wait forever for a submission that does not exist. (A submission the
        // queue DID take whose fence never signalled can only be a lost device, and its teardown releases everything.)
        owner.noteCompletion(submission);
    }
    const VkResult fence_result = submitted ? owner.device_table.vkWaitForFences(owner.device, 1U, &completion, VK_TRUE, UINT64_MAX) : submit_result;
    const bool     completed    = fence_result == VK_SUCCESS;
    if (completed) {
        ++books.progress.completed;
        // THE COMPLETION EVIDENCE THE PARK QUEUE WAITS FOR (see releaseLater): this submission's GPU work is
        // provably done, so every object a release handed over while it was in flight may now go - once every earlier
        // submission is proven too, which is what the device's watermark folds (see DeviceClock).
        owner.noteCompletion(submission);
        // THE PAIR IS READABLE NOW (the fence says the frame ran): one read, one value, and the report carries it as
        // the frame's device time (see FrameTiming). THE FIELD OPENED DISENGAGED (see where the books open), and this
        // read is the only thing that engages it - so a frame the clock did not sample, and a read the driver would
        // not answer, both stay absent rather than repeating a number this frame never measured.
        if (recording.per_pass_clock) {
            recording.stamp_values.resize(recording.query_count, 0U);
            const std::vector<std::uint64_t>& stamps = recording.stamp_values;
            if (owner.device_table.vkGetQueryPoolResults(owner.device,
                                                         timestamp_pool,
                                                         0U,
                                                         recording.query_count,
                                                         recording.stamp_values.size() * sizeof(std::uint64_t),
                                                         recording.stamp_values.data(),
                                                         sizeof(std::uint64_t),
                                                         VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
                stamps[1] > stamps[0])
            {
                const double              to_micros = static_cast<double>(owner.timestamp_period) / 1000.0;
                vn::graphics::FrameTiming timing;
                timing.gpu_micros = static_cast<std::uint64_t>(static_cast<double>(stamps[1] - stamps[0]) * to_micros);
                // PER-PASS ATTRIBUTION, in EXECUTION order: pass i spans the boundary that ENDED the pass before it to
                // its own (the frame's start for the first), and the name is the frame's own - a report a host can match
                // against the plan it read (see PassTiming).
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
                books.timing = std::move(timing);
            }
        }
    }
    if (completed) {
        // A FENCE IS RESET ONLY AFTER IT SIGNALED: a submission the queue refused never associated it with anything,
        // while a fence whose wait failed may still be associated with an incomplete queue command - and
        // `VUID-vkResetFences-pFences-01123` forbids resetting that one. A failed wait ends the session anyway; the
        // next initialize() creates a fresh fence.
        (void)owner.device_table.vkResetFences(owner.device, 1U, &completion);
    }
    // THE FILL IS PROVABLY COMPLETE (ResidencyClaims rule 2): every geometry this frame uploaded becomes usable by
    // every driver. A frame the fence did not complete publishes nothing - its claim is withdrawn when `frame_builds`
    // dies at the end of this call, so no key is left Uploading (`P1`).
    if (completed) {
        frame_builds.publishAll();
    }
    // The per-draw uniform buffers were named by the command buffer that just finished (or failed to): the queue is
    // idle either way, so the bytes can go - and only THIS driver's texture staging, never a frame that is still
    // recording (see ContentImages::BatchId).
    owner.caches.endFrame(uploadBatch(), completed);

    if (!completed) {
        // THE FRAME DID NOT RUN, SO ITS COMMANDS MOVED NOTHING: the same rewind the end-of-buffer failure takes (see
        // rewindUnrunFrame). A submit that failed wrote no pixel; a fence that failed may have written some, and
        // treating it as "did not run" is the SAFE reading - `Undefined` discards content instead of loading a picture
        // nobody can vouch for.
        rewindUnrunFrame();
        // A LOST DEVICE GETS ITS OWN SENTENCE, ONCE (see noteDeviceLost); the generic one is for the failures a retry
        // can still fix, which is the difference that matters to a host.
        if (!owner.noteDeviceLost(submit_result, "vkQueueSubmit") && !owner.noteDeviceLost(fence_result, "vkWaitForFences")) {
            owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::SubmissionFailed,
                                          u8"vk.frame.did_not_complete",
                                          u8"vk: the frame's command buffer did not run to completion"));
        }
    }

    // THE FRAME'S TAIL: the executor is what presents the frame it ran (see RenderFrameExecutor::executeFrame).
    // THE ANSWER IS THE FRAME'S PROMISE, NOT THE IMAGE'S HOLD (see FrameRecording::picture_owed): a frame that took the
    // surface's image owes it a picture, and only a present keeps that promise. The give-back above returns the IMAGE
    // and deliberately keeps the promise, so the one failure a host must act on (`PresentOutcome::Lost`) is reachable
    // on the paths it exists for - and a frame that never took an image answers `Skipped`, which is "there was nothing
    // to present" (see PresentOutcome).
    PresentOutcome outcome = PresentOutcome::Skipped;
    if (recording.picture_owed && recording.window != nullptr) {
        outcome = completed ? recording.window->present() : recording.unrunOutcome();
        if (recording.window->deviceLost()) {
            // A present that found the device gone is the same session-level fact as a lost submit: one report, and
            // the frame's Lost outcome is what the host acts on (see PresentOutcome::Lost).
            (void)owner.noteDeviceLost(VK_ERROR_DEVICE_LOST, "vkQueuePresentKHR");
        }
        if (outcome == PresentOutcome::Presented) {
            ++books.progress.presented;
        }
    }
    return outcome;
}

vn::graphics::PrepareReport FrameDriver::prepareFrame(const FrameDescription& frame, PresentTarget* present_to)
{
    using vn::graphics::EngineNotReadyReason;
    using vn::graphics::PrepareReport;

    // THE SAME GATE AS executeFrame, because a warm-up records and may submit a transfer batch of its own (see
    // ADR-2026-11-14): a warm-up racing a frame would share this driver's command pool. `Refused` carries no reason -
    // the report says which refusal it was (see executeFrame).
    const vn::graphics::FrameGate::Exclusive frame_lease = frames.enterExclusive();
    if (!frame_lease) {
        if (frame_reentry_report.shouldReport()) {
            owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::PassProtocolViolation,
                                          u8"vk.session.frame_reentry",
                                          u8"vk: a warm-up was started from the thread that is already driving a frame "
                                          u8"(a hook or a sink drove another engine); it was refused - a device drives one "
                                          u8"frame at a time"));
        }
        return PrepareReport{ PrepareReport::Outcome::Refused };
    }

    // THE SAME GATE AS executeFrame, in its SHARED form: a warm-up records transfers only, so it may overlap another
    // driver's frame - but never a frame of this thread (both gates answer an empty lease for that), which is
    // `Refused` here because a warm-up records and may submit, exactly like a frame.
    const vn::graphics::FrameGate::Shared device_body = owner.body_gate.enterShared();
    if (!device_body) {
        if (frame_reentry_report.shouldReport()) {
            owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::PassProtocolViolation,
                                          u8"vk.session.frame_reentry",
                                          u8"vk: a warm-up was started from a thread that is already inside a frame of "
                                          u8"this device (a hook or a sink drove another engine); it was refused - a "
                                          u8"thread drives one frame at a time"));
        }
        return PrepareReport{ PrepareReport::Outcome::Refused };
    }

    if (!(owner.device != VK_NULL_HANDLE && !owner.device_lost)) {
        // "There is nothing to prebuild" and "the device is not up" are different answers (see PrepareReport).
        return PrepareReport{ PrepareReport::Outcome::NotReady, EngineNotReadyReason::NotInitialized };
    }

    // WHICH SURFACE THE FRAME NAMES - the same resolution executeFrame makes (see resolvePresenter), minus everything
    // that would touch it: nothing is acquired, resized or presented, and the frame water level does not move (see
    // RenderFrameExecutor::prepareFrame, P11). The ONE command buffer this call records holds transfers only.
    WindowTarget* window = resolvePresenter(present_to);
    if (present_to != nullptr) {
        if (window == nullptr) {
            if (owner.prepare_target_report.shouldReport()) {
                owner.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.window.foreign_target",
                                              u8"vk: a frame named a surface target this device did not hand out; nothing was prepared"));
            }
            return PrepareReport{ PrepareReport::Outcome::Refused };
        }
        owner.prepare_target_report.rearm(); // the frame named a target this device handed out
    }

    // THE WARM-UP OPENS A FRAME ON THE CLOCK (see ADR-2026-11-14) so a release announced while it runs has a frame
    // body to be told apart from - and if it submits its transfer batch, that submit takes a SUBMISSION number like
    // any other (see DeviceClock). A warm-up that records nothing spends the token without becoming a submission.
    const vn::graphics::FrameToken warmup_token = owner.beginFrame();
    FrameTokenCloser               warmup_close{ owner, warmup_token };
    // THE WARM-UP'S ADMISSIONS (F4): a warm-up may BUILD a geometry too, and it publishes on its own evidence - the
    // return of its transfer-only submit (see `ResidencyClaims` rule 2 and `FrameBuilds`). The driver's
    // reusable book serves both frame verbs, so a warm-up pays no per-frame allocations either.
    frame_builds.begin(clock_window);

    struct FrameBuildsCloser {
        FrameBuilds& builds;

        ~FrameBuildsCloser()
        {
            builds.clear();
        }
    } builds_closer{ frame_builds };

    const ContentTotals before = owner.contentNumbers();
    PrepareReport       report;
    report.outcome = PrepareReport::Outcome::Prepared;
    // THE ONE THING THIS CALL MAY SUBMIT IS A TRANSFER BATCH OF ITS OWN (see RenderFrameExecutor::prepareFrame and
    // ADR-2026-11-14): the builds that need a command buffer - the 1x1 stand-in and every material texture of a pass -
    // are recorded on one command buffer here, submitted on the device's own fence and waited for before this call
    // answers. It is NOT a frame: no swapchain image is acquired, no rendering instance opens, nothing is drawn or
    // presented, and `books.progress` does not move. The buffer is the DRIVER's (see create) and is begun only when the
    // walk claimed a pass.

    // THE WORKLOAD THE FRAME ASKS FOR, computed by the SDK (see FrameCounts): one definition, so this backend and the
    // reference one cannot report different counts for the same frame - and the rule is the one a recorded frame's
    // `FrameCounters` follows (a pass that draws something or announces a clear).
    const vn::graphics::FrameCounts counts = vn::graphics::frameCountsOf(frame);
    report.passes                          = counts.passes;
    report.draw_packets                    = counts.draw_packets;
    report.draws                           = counts.draws;

    // A WARM-UP WALKS THE SAME PASSES A FRAME WOULD (see claimPasses): one rule for "which passes can this device run,
    // and which claims does each take", so a preparation cannot build what a frame would not run - or skip a claim a
    // frame must take (the depth LENDER among them, which the old second walker had lost). @ref PassMode::Prepare is the
    // only difference: nothing is acquired, presented or counted.
    frame_head.beginFrame(frame.passes.size());
    recording.clear();

    // A WARM-UP DROPS ITS STRONG REFERENCES TOO (see the recorded frame's closer): it is the same walk and the same
    // heads, so the same rule - the frame's hold ends with the frame.
    struct FrameHoldCloser {
        FrameHead&      head;
        FrameRecording& recording;

        ~FrameHoldCloser()
        {
            head.clear();
            recording.clearMovedLayouts();
        }
    } hold_closer{ frame_head, recording };

    TargetTable::Claims target_claims = owner.target_table.claim(clock_window);
    (void)claimPasses(frame, window, PassMode::Prepare, target_claims, frame_head, recording);

    // THE BATCH IS OPENED BEFORE THE HEAD RESOLVES, because the head RECORDS the copies (see resolveFrameHead): a
    // buffer-to-image copy and its transition may not be recorded inside a rendering instance, and a warm-up's only
    // command buffer is this one. A frame nothing can be built for never begins it.
    bool batch_open{ false };
    if (!frame_head.passes().empty()) {
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (owner.device_table.vkBeginCommandBuffer(commands, &begin) == VK_SUCCESS) {
            batch_open = true;
        }
        else {
            owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::SubmissionFailed,
                                          u8"vk.prepare.batch_failed",
                                          u8"vk: the preparation's transfer batch could not be recorded; nothing was prepared"));
        }
    }
    if (batch_open) {
        // THE SAME RESOLUTION A RECORDED FRAME RUNS (see resolveFrameHead): programs, streams, pipelines and every
        // texture upload, so the frame that follows finds all of it resident and records nothing.
        resolveFrameHead(frame_head, frame_builds);
        // WHAT THE HEAD COULD NOT RESOLVE IS REPORTED HERE, the way the frame path reports it where the draw is.
        for (const FrameHead::Pass& pass_head : frame_head.passes()) {
            for (const FrameHead::Packet& packet : pass_head.packets) {
                if (!packet.refusal.isRefused()) {
                    continue;
                }
                recording.content_refused = true;
                if (content_report.shouldReport()) {
                    owner.report(deviceDiagnostic(DiagnosticSeverity::Warning, packet.refusal.category(), packet.refusal.code(), packet.refusal.message()));
                }
            }
        }
    }

    // THE BATCH RUNS BEFORE THIS CALL ANSWERS: one submit on the device's frame fence, no semaphore (nothing was
    // acquired, so the queue has nothing to wait for), one wait, and the staging buffers go as soon as the copies
    // have run - the release the frame path reaches through ContentDraw::endFrame -> ContentImages::releaseFrame.
    // WHETHER THE WARM-UP'S FILL IS PROVABLE (F4): a batch that never closed or never ran publishes nothing, and the
    // geometries it claimed are withdrawn when `warmup_builds` dies - so no key is left Uploading.
    bool transfers_completed = true;
    if (batch_open) {
        if (owner.device_table.vkEndCommandBuffer(commands) != VK_SUCCESS) {
            // THE BUFFER NEVER CLOSED, so whatever it recorded never ran - and it cannot be recorded again: the copies
            // were already recorded against entries this call made resident. Said plainly, because "the next frame
            // uploads it again" would be a promise the revision check does not keep.
            transfers_completed = false;
            owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::SubmissionFailed,
                                          u8"vk.prepare.batch_not_closed",
                                          u8"vk: the preparation's transfer batch could not be closed; the copies it recorded never ran"));
        }
        else if (!owner.caches.hasPendingUploads(uploadBatch())) {
            // ZERO WORK, ZERO SUBMIT: an unchanged frame records no copy, so there is nothing to run and nothing is
            // submitted - the property a second prepare of the same frame is observed by (see ADR-2026-11-14).
        }
        else {
            VkCommandBufferSubmitInfo command_info{};
            command_info.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
            command_info.commandBuffer = commands;
            VkSubmitInfo2 submit{};
            submit.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
            submit.commandBufferInfoCount = 1U;
            submit.pCommandBufferInfos    = &command_info;
            std::uint64_t  submission{ 0 };
            const VkResult submit_result = [&]() {
                // THE QUEUE IS EXTERNALLY SYNCHRONIZED (see DeviceCore::queue_submit): held for the driver call only.
                const std::lock_guard<std::mutex> submit_held(owner.queue_submit);
                if (owner.takeSubmitRefusal()) {
                    return VK_ERROR_OUT_OF_HOST_MEMORY; // the test door (see Device::refuseNextSubmit)
                }
                // THE SUBMISSION'S NUMBER (see DeviceClock): a warm-up's transfer batch is submitted work, and work
                // submitted here may name a released object just like a frame's may.
                submission = owner.noteSubmission();
                return owner.device_table.vkQueueSubmit2(owner.queue, 1U, &submit, completion);
            }();
            const bool     submitted = submit_result == VK_SUCCESS;
            const VkResult fence_result =
                submitted ? owner.device_table.vkWaitForFences(owner.device, 1U, &completion, VK_TRUE, UINT64_MAX) : submit_result;
            const bool completed   = fence_result == VK_SUCCESS;
            transfers_completed    = completed;
            warmup_close.submitted = submitted;
            // ONLY A PROVEN SUBMISSION IS COMPLETION EVIDENCE: a batch the queue refused never ran (nothing it named
            // will execute); one whose fence signalled is proven. A batch the queue accepted whose fence failed may
            // still be executing, so its number stays pending - proving it here would let the park destroy images a
            // lost device's submission can still read.
            if (submission != 0 && (completed || !submitted)) {
                owner.noteCompletion(submission);
            }
            if (completed) {
                // ONLY A SIGNALED FENCE MAY BE RESET (VUID-vkResetFences-pFences-01123): a refused submit never
                // associated it, and a failed wait leaves it on an unfinished queue command (the session ends).
                (void)owner.device_table.vkResetFences(owner.device, 1U, &completion);
            }
            if (!completed && !owner.noteDeviceLost(submit_result, "vkQueueSubmit") && !owner.noteDeviceLost(fence_result, "vkWaitForFences")) {
                // The staging buffers stay: the next frame's releaseFrame lets go of them once its own queue is idle.
                // They cannot buy a re-upload, though - the entries were already made resident with what the copies were
                // going to write - so this says what actually happened rather than promising a retry: a queue that
                // refuses a submit is a device-level failure (out of memory or lost device), not a content problem.
                owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                              DiagnosticCategory::SubmissionFailed,
                                              u8"vk.prepare.batch_not_run",
                                              u8"vk: the preparation's transfer batch did not run (the queue refused it); the images it "
                                              u8"was going to fill were never written"));
            }
        }
    }

    // THE BATCH IS CLOSED ON EVERY PATH (see ContentCaches::endFrame): what ran is published, what did not is parked -
    // and a call that never opened a command buffer has no batch to close (the call is a no-op then). THE BATCH IS THE
    // DRIVER'S, not the verb's: a warm-up records its copies into the same book its frames use, so the fence it waits
    // for is the evidence for both (@ref FrameDriver::uploadBatch).
    owner.caches.endFrame(uploadBatch(), transfers_completed);

    // THE WARM-UP'S FILL IS PROVABLY COMPLETE (ResidencyClaims rule 2): publish every geometry it built. A batch with
    // zero work submits nothing, and nothing was pending - the fills were host copies - so that path publishes too.
    if (transfers_completed) {
        frame_builds.publishAll();
    }

    // WHAT THIS CALL BUILT, not what is resident: a second prepare of an unchanged frame answers zeros (see
    // PrepareReport). `uploads` counts BOTH kinds FrameUploads reports - the streams this call uploaded and the
    // textures it made resident (see ADR-2026-11-14). `sets` stays 0 because no descriptor set outlives a frame here.
    if (!recording.content_refused) {
        content_report.rearm(); // every draw the call named was prepared: the episode is over
    }
    if (!recording.claim_refused) {
        claim_conflicts.clear(); // no pass lost its target this preparation: the conflict episode is over
    }
    const ContentTotals after = owner.contentNumbers();
    report.halves             = after.program_builds - before.program_builds;
    report.pipelines          = after.pipeline_builds - before.pipeline_builds;
    report.uploads            = (after.stream_builds - before.stream_builds) + (after.texture_builds - before.texture_builds);
    return report;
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
        const std::lock_guard<std::mutex> held(books_mutex);
        report.counters = answered_books.counters;
        report.progress = answered_books.progress;
        report.uploads  = answered_books.uploads; // the closed frame's own delta; disengaged until a frame ran
        report.timing   = answered_books.timing;  // the device's own clock; disengaged when it keeps none (see FrameTiming)
        report.locking  = answered_books.locking; // what that frame spent on the cache lock
    }

    vn::graphics::RetentionStats retention;
    retention.released_nodes                                = owner.released_nodes;
    // THE QUEUE IS THE ONE COUNTING (see releaseLater): a release it could not park idles the device instead, and
    // a report that kept its own number would disagree with `retirementNumbers()` about the same fact.
    const DeviceCore::RetirementSnapshot retirement_numbers = owner.retirementNumbers();
    retention.device_waits                                  = retirement_numbers.device_waits;
    if ((owner.device != VK_NULL_HANDLE && !owner.device_lost)) {
        // WHAT IS RESIDENT, PER KIND: the three kinds this backend retains, composed here where all three tables are
        // reachable. Material blocks and descriptor sets are per-frame objects, so no row claims them.
        vn::graphics::ResidencyLedger ledger;
        owner.noteResidency(ledger);
        retention.residency = std::move(ledger);

        // WHAT THE POOL HOLDS NOW (see DeviceMemory): the byte account the ledger deliberately does not total. It is
        // the DEVICE's figure, not one driver's - a second driver reads the same pool - and the pool answers under its
        // own lock, so this is safe while another session's frame runs. Only the five byte figures travel: the block
        // and slice counters are the witness a test reads from `memoryStats()`, not a host fact.
        const MemoryStats          pool = owner.allocator.stats();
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
