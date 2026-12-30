#include <vine/backend_vk/internal/FrameDriver.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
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
#include <vine/backend_vk/internal/DeviceFacts.hpp>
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
#include <vine/graphics/DrawAbi.hpp>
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
 * - THE UPLOAD BATCH SETTLES EXACTLY ONCE ON EVERY EXIT (`settleUploadBatch`): a path that arms the batch and returns
 *   without a verdict lets the destructor settle `Refused`, so no future early return can leave recorded copies
 *   pending. The verdict stays owned here instead of being repeated at every failure return.
 * - `claims()` is what `claimPasses` walks against (see `TargetTable::Claims`); it opens and releases the driver's
 *   one reusable claim set, so the held-target storage survives across frames.
 */
struct FrameDriver::FrameRun {
    FrameDriver&                      driver;
    FrameWorkspace&                   workspace;
    const bool                        publishes_books;
    FrameToken                        token{ 0 };
    std::optional<ContentBatchVerdict> upload_batch_verdict{}; ///< Armed when the frame may record uploads; settled once.

    FrameRun(FrameDriver& session, const FrameDescription& frame, const bool books)
      : driver(session)
      , workspace(session.workspace_)
      , publishes_books(books)
      , token(session.owner_.beginFrame())
    {
        // THE FRAME'S BOOKS OPEN HERE AND CLOSE ON EVERY EXIT (see closeFrameBooks): the report always describes the
        // frame that just ended - an empty one included - and the upload numbers are this frame's own delta.
        workspace.content_before = driver.contentNumbers();
        workspace.submitted      = false;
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
        driver.workspace_.admissions.begin(driver.driver_id_);
        // THE PASSES THIS FRAME WILL RUN ARE CLAIMED BY ONE WALKER, SHARED WITH THE WARM-UP (see claimPasses): "which
        // passes can this device run, and which claims does each take" has ONE answer, so a warm-up cannot miss a
        // claim a frame must take - or build what a frame would not run (`G1` / `G5`).
        driver.workspace_.head.beginFrame(frame.passes.size());
        driver.workspace_.recording.clear();
        // THIS FRAME'S TARGET CLAIMS: the driver's one set is reopened here, keeping the held-target storage across
        // frames, and every early return below releases it in the destructor (`P3`).
        workspace.claims.open(driver.owner_.target_table, driver.driver_id_);
    }

    ~FrameRun()
    {
        // AN ARMED BUT UNSETTLED BATCH NEVER RAN: the frame exited before reaching the queue, so its pending copies
        // are refused here instead of being left for the next frame to reuse.
        settleUploadBatch(ContentBatchVerdict::Refused);
        // THE RELEASES RUN IN REVERSE OF THE OPENS (see the constructor): the target claims go first, then the frame's
        // hold on the records it read and wrote, then the admissions, then the books (a recorded frame), then the token.
        workspace.claims.releaseAll();
        // THE FRAME'S HOLD ON ITS TARGETS ENDS WITH THE FRAME (see PassTarget and FrameHead::Pass): the pass slots
        // keep the records this frame draws into AND the ones it reads (its full-screen sources, its shadow map), and
        // the park's turn runs at a frame end - dropping them here (on every return) is what lets that turn destroy a
        // released target instead of carrying it a whole frame longer.
        workspace.head.clear();
        workspace.recording.clearFrameRecords();
        workspace.admissions.clear();
        if (publishes_books) {
            driver.closeFrameBooks(workspace.content_before, workspace.recording.counters);
        }
        driver.owner_.finishFrame(token, workspace.submitted);
        workspace.submitted      = false;
        workspace.content_before = ContentTotals{};
    }

    TargetTable::Claims& claims() noexcept
    {
        return workspace.claims;
    }

    /**
     * @brief Arms this run's upload-batch settlement (idempotent: a later call keeps the first armed verdict).
     *
     * @details
     * - Called once the frame can record uploads (a begun command buffer, before the frame head resolves). An armed
     *   run that never states a verdict settles `Refused` in its destructor.
     */
    void armUploadBatch() noexcept
    {
        if (!upload_batch_verdict.has_value()) {
            upload_batch_verdict = ContentBatchVerdict::Refused;
        }
    }

    /**
     * @brief Settles the upload batch with @p verdict when armed (no-op for an unarmed run or a second call).
     *
     * @param verdict What the queue proved about the batch (see ContentBatchVerdict).
     */
    void settleUploadBatch(const ContentBatchVerdict verdict) noexcept
    {
        if (!upload_batch_verdict.has_value()) {
            return;
        }
        upload_batch_verdict.reset();
        driver.owner_.caches.endFrame(driver.uploadBatch(), verdict);
    }
};

FrameDriver::FrameDriver(DeviceCore& owner_device) noexcept
  : owner_(owner_device)
  , recorder_(owner_device.caches, scratch_)
  , planner_(owner_device.caches)
{}

FrameDriver::~FrameDriver()
{
    destroy();
}

void FrameDriver::setDefaultContentProgram(vn::sptr<const vn::graphics::ShaderProgram> program)
{
    // THE VALUE, NOT THE OBJECT: what a frame records is the text that was current when the host announced it, so a
    // later edit of the program cannot change a frame that is already described.
    const std::lock_guard<std::mutex> program_held(program_mutex_);
    default_program_ = program != nullptr ? program->description() : vn::sptr<const vn::graphics::ShaderProgramDescription>{};
}

bool FrameDriver::ensureCompletionFence() noexcept
{
    if (owner_.takeFenceRefusal()) {
        return false;
    }
    if (completion_ != VK_NULL_HANDLE) {
        return true;
    }
    VkFenceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (owner_.device_table.vkCreateFence(owner_.device, &info, nullptr, &completion_) != VK_SUCCESS) {
        completion_ = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

void FrameDriver::reportFenceFailure(const char8_t* const sentence)
{
    owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                  DiagnosticCategory::SubmissionFailed,
                                  u8"vk.frame.fence_failed",
                                  vn::String(sentence)));
}

FrameDriver::CreateRefusal FrameDriver::create()
{
    // A SESSION BOUNDARY STARTS WITH FRESH EPISODES (see ReportEpisodes): the frame causes and the per-target
    // conflict set describe one session's answers, so a rebuilt session must report its first refusal rather than
    // inheriting the previous session's silence.
    episodes_.rearmAll();
    claim_conflicts_.clear();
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
    if (completion_ == VK_NULL_HANDLE && !ensureCompletionFence()) {
        return CreateRefusal::Fence;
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

bool FrameDriver::createScratch()
{
    if (!scratch_.create(owner_.device_table,
                         owner_.device,
                         owner_.allocator,
                         owner_.resourceTokens(),
                         owner_.caches.uniformAlignment(),
                         owner_.caches.contentSetLayout(),
                         owner_.caches.drawSetLayout(),
                         owner_.caches.fullscreenSetLayout(),
                         detail::kMaxCachedSets,
                         owner_.caches.batchDrawSetLayout())) {
        return false;
    }
    // THE COORDINATOR MINTS THE BATCH ID (see ContentUploadBatches::open): the driver holds the handle while its
    // scratch exists, and drops it in destroyScratch() before the scratch goes. An empty handle means the coordinator
    // could not record the open batch (host allocation failure), so the scratch comes back down and the driver fails
    // cleanly instead of recording under batch 0.
    upload_batch_ = owner_.caches.openUploadBatch();
    if (!upload_batch_.valid()) {
        scratch_.destroy();
        return false;
    }
    // EVERY DRIVER OWNS ITS OWN CLOCK: a borrowed driver comes up here, after the device has learned whether its
    // queue family can write timestamps, so its frames answer the FrameTiming the advertised GpuTimings feature
    // promises instead of staying disengaged for the session's life.
    if (const DeviceFacts* facts = owner_.facts(); facts != nullptr) {
        (void)clock_.create(owner_.device_table, owner_.device, *facts);
    }
    return true;
}

void FrameDriver::destroyScratch() noexcept
{
    // THE BATCH CLOSES BEFORE THE SCRATCH IT BELONGS TO: no batch book survives a destroyed driver, and the id is
    // never reused.
    upload_batch_ = ContentBatchHandle{};
    scratch_.destroy();
}

void FrameDriver::destroy() noexcept
{
    // AN UNFINISHED FRAME'S OBLIGATIONS MUST NOT OUTLIVE THE TABLES THEY NAME: clearing here is idempotent when every
    // frame path already ran its guard, and keeps a driver destroyed between frames from holding a stale claim, a
    // target/record share or a residency ticket.
    workspace_.claims.releaseAll();
    workspace_.head.clear();
    workspace_.recording.clearFrameRecords();
    workspace_.admissions.clear();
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
        for (const VkFence fence : retired_fences_) {
            if (fence != VK_NULL_HANDLE) {
                owner_.device_table.vkDestroyFence(owner_.device, fence, nullptr);
            }
        }
        retired_fences_.clear();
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
    }
    clock_.destroy();
    books_             = FrameBooks{};
    {
        // THE ANSWER GOES WITH THE SESSION: a report read after this driver is destroyed must not describe a frame
        // whose objects no longer exist.
        const std::lock_guard<std::mutex> held(books_mutex_);
        answered_books_ = FrameBooks{};
    }
    default_program_ = nullptr;
}

std::uint64_t FrameDriver::frameHeadStorageGrows() const noexcept
{
    return workspace_.head.storageGrows();
}

RecordingNumbers FrameDriver::recordingNumbers() const noexcept
{
    RecordingNumbers numbers;
    numbers.barrier_dependencies = workspace_.tally.dependencies;
    numbers.barriers             = workspace_.tally.barriers;
    numbers.state_commands       = recorder_.stateCommands();
    numbers.buffer_binds         = recorder_.bufferBinds();
    numbers.material_packs       = recorder_.materialPacks();
    numbers.content_set_reuses   = recorder_.contentSetReuses();
    numbers.program_resolutions  = planner_.programResolutions();
    numbers.pipeline_resolutions = planner_.pipelineResolutions();
    numbers.debug_labels         = debug_labels_;
    numbers.batches              = recorder_.batchCount();
    numbers.batch_runs           = recorder_.batchRuns();
    numbers.indirect_draws       = recorder_.indirectDraws();
    numbers.batch_records        = recorder_.batchRecords();
    numbers.fallback_draws       = recorder_.fallbackDraws();
    numbers.batch_buffer_bytes   = static_cast<std::uint64_t>(scratch_.batchDataBytes());
    return numbers;
}

FrameDriver::ScratchNumbers FrameDriver::scratchNumbers() const noexcept
{
    return ScratchNumbers{ scratch_.ringBuilds(), scratch_.setBuilds(), scratch_.setsLive() };
}

ContentTotals FrameDriver::contentNumbers() const noexcept
{
    const ContentCaches::Numbers numbers = owner_.caches.numbers();
    ContentTotals                totals;
    totals.stream_builds           = numbers.geometry.stream_builds;
    totals.stream_bytes            = numbers.geometry.stream_bytes;
    totals.program_builds          = numbers.programs.program_builds;
    totals.pipeline_builds         = numbers.programs.pipeline_builds;
    totals.texture_builds          = numbers.images.builds;
    totals.texture_bytes           = numbers.images.bytes;
    // THE LOCK'S OWN NUMBERS, read WITHOUT it (both are atomic): a frame's `locked` delta must not depend on the
    // sample taking the lock it measures.
    totals.cache_lock_acquisitions = owner_.caches.lockAcquisitions();
    totals.cache_lock_waits        = owner_.caches.lockWaits();
    return totals;
}

bool FrameDriver::resolveShadowSource(std::span<const vn::graphics::ImageSource>   inputs,
                                      std::span<const vn::graphics::RenderTarget*> lent,
                                      std::shared_ptr<TargetObjects>&              record,
                                      ShadowSource&                                out) const
{
    record.reset();
    out = ShadowSource{};
    for (const vn::graphics::ImageSource& input : inputs) {
        if (input.target == nullptr || !input.isProduced()) {
            continue;
        }
        const vn::graphics::RenderTarget&    map       = *input.target;
        const std::shared_ptr<TargetObjects> map_entry = owner_.target_table.lookup(&map);
        if (map_entry == nullptr || !map_entry->built() || !map_entry->hasDepth()) {
            continue;
        }
        const vn::rptr<const vn::graphics::Light> light           = map.shadowOf();
        const std::optional<vn::math::Mat4d>      view_projection = map.producerViewProjection();
        if (light == nullptr || !view_projection.has_value()) {
            continue; // not a map, or a map nobody said how to read (shading nothing is the honest answer)
        }
        if (!map.isDepthPromoted()) {
            // The host said this target's depth is NOT to be read as a texture (RenderTarget::setDepthPromotion):
            // binding it anyway would serve a picture the host declared it does not want (`TargetDesc::sampled_depth`
            // is the build fact that keeps a multisampled resolve from being created for it).
            continue;
        }
        if (std::find(lent.begin(), lent.end(), &map) != lent.end()) {
            // LENDING REVOKES SAMPLING: another target in this frame draws against this map's depth, so the image
            // has to stay a depth attachment - a shader cannot sample it and a pass cannot attach it in the same
            // frame (see RenderTarget::shareDepth). Skipped rather than transitioned, because the transition the
            // borrower's pass depends on is the one already in effect.
            continue;
        }
        // A MAP THAT BORROWS ITS DEPTH OWNS NO PICTURE, so there is nothing for a shader to read: sampling it would
        // bind a null view with the switch on. The borrower's depth belongs to its lender, which is what the pass
        // that SAMPLES would have to name instead. A multisampled map declared UNREAD has no picture for the same
        // reason (see TargetObjects::hasDepthPicture): nothing was resolved into one.
        const VkImageView picture = map_entry->depthPictureView();
        if (picture == VK_NULL_HANDLE) {
            continue;
        }

        out.view                = picture;
        out.view_token          = map_entry->depthPictureViewToken();
        out.has_view_projection = true;
        out.view_projection     = *view_projection;
        out.light               = light->id();
        record                  = map_entry;
        return true;
    }
    return false;
}

void FrameDriver::noteResidency(vn::graphics::ResidencyLedger& ledger) const
{
    const ContentCaches::Numbers     numbers          = owner_.caches.numbers();
    const ContentGeometry::Progress& geometry_numbers = numbers.geometry;
    const ContentPrograms::Progress& program_numbers  = numbers.programs;
    const ContentImages::Progress&   image_numbers    = numbers.images;
    ledger.note(vn::graphics::ResidencyRow{ .kind    = vn::graphics::ResidencyKind::Geometry,
                                            .live    = geometry_numbers.streams_live,
                                            .bytes   = geometry_numbers.stream_bytes_live,
                                            .built   = geometry_numbers.stream_builds,
                                            .retired = geometry_numbers.stream_releases });
    ledger.note(vn::graphics::ResidencyRow{ .kind    = vn::graphics::ResidencyKind::Textures,
                                            .live    = image_numbers.live,
                                            .bytes   = image_numbers.live_bytes,
                                            .built   = image_numbers.builds,
                                            .retired = image_numbers.releases });
    ledger.note(vn::graphics::ResidencyRow{ .kind = vn::graphics::ResidencyKind::Materials, .bytes = 0U });
    ledger.note(vn::graphics::ResidencyRow{ .kind    = vn::graphics::ResidencyKind::Programs,
                                            .live    = program_numbers.pipelines_live,
                                            .built   = program_numbers.pipeline_builds,
                                            .retired = program_numbers.pipeline_releases });
}

void FrameDriver::closeFrameBooks(const ContentTotals& before, const vn::graphics::FrameCounters& counters) noexcept
{
    const ContentTotals after = contentNumbers();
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
    workspace_.recording.content_refused = true;
    if (episodes_[FrameCause::Content].shouldReport()) {
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning, refusal.category(), refusal.code(), refusal.message()));
    }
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
                                                    FrameRecording& recording)
{
    // ONE QUESTION, THREE ANSWERS (`G4`): "no presenter this device handed out", "the presenter has no
    // live swapchain" and "the presenter is fine" used to be two answers, and the second was reported as the first - so
    // a host whose own window lost its chain was told it had passed a foreign presenter.
    if (recording.window == nullptr) {
        owner_.windows.reportPresenterMissing();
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
        owner_.windows.reportWindowNotReady(*recording.window);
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
            if (!owner_.deviceUp()) {
                // The queue service already recorded the session loss; the walk stops so later passes do not build
                // against a lost device.
                return PassClaim::DeviceLost;
            }
            const WindowTarget::PresentationState state = recording.window->presentationState();
            if (state == WindowTarget::PresentationState::SurfaceLost) {
                recording.window_lost = true;
            }
            owner_.windows.reportAcquireFailure(*recording.window, why);
            recording.window_refused = true;
            recording.refused_pass   = true;
            return PassClaim::Skipped;
        }
        owner_.windows.rearmAcquire(); // the image arrived: this episode is over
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
    owner_.windows.rearmPresenter();
    owner_.windows.rearmNotReady();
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
                                                    FrameRecording& recording)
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
                                               FrameRecording&         recording)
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

void FrameDriver::resolveReadSet(FrameHead& head, FrameRecording& recording)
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
            (void)resolveShadowSource(pass_head.entry->inputs, recording.lent_depths, pass_head.shadow_map, pass_head.shadow);
        }
    }
}

void FrameDriver::resolveFrameHead(FrameHead& head, FrameAdmissions& frame_admissions)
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
    const DeviceFacts* const facts = owner_.facts();
    const bool batch_draw_supported = facts != nullptr && batchedDrawsSupported(*facts);
    const std::uint32_t max_draw_indirect_count =
      facts != nullptr && facts->max_draw_indirect_count != 0U ? facts->max_draw_indirect_count : std::numeric_limits<std::uint32_t>::max();
    const BatchRecordBufferLayout batch_record_layout = facts != nullptr ? batchRecordBufferLayout(*facts) : BatchRecordBufferLayout{};
    const ContentPlanner::ResolveContext resolve_context{ cache_lock,
                                                          commands_,
                                                          uploadBatch(),
                                                          frame_admissions,
                                                          &workspace_.tally,
                                                          batch_draw_supported,
                                                          max_draw_indirect_count,
                                                          batch_record_layout.chunk_bytes,
                                                          batch_record_layout.records_per_chunk };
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
                // THE SOURCE BOUNDS THE HEAD'S WORK: a full-screen packet whose source was never built, has no
                // sampleable picture or is wider than the ABI's sampler bindings is refused by the recorder BEFORE it
                // binds anything - so the head resolves no stand-ins and uploads no imports for a draw that can never
                // record. The predicates are FullscreenSource's, shared with the recorder, so the two cannot drift.
                const std::shared_ptr<TargetObjects>& source_record = pass_head.sources[packet_index];
                if (source_record == nullptr || !source_record->built()) {
                    continue;
                }
                const ContentDraw::FullscreenSource source = ContentDraw::FullscreenSource::fromTarget(*source_record);
                if (!source.hasPicture() || !source.fitsAbi()) {
                    continue;
                }
                const std::uint32_t used = source.samplerBindingCount();
                // The destination's stand-in, its sampler and the shadow sampler are frame facts; a full-screen draw
                // samples the target it names (assembled where the source is), not a material's slots.
                planner_.resolveFrameTextures(head, packet.refusal, resolve_context);
                // AND THE PASS' DECLARED IMPORTS: the textures its input list names are uploaded here (a copy may not be
                // recorded inside a rendering instance) and resolved into `plan.imports`; the recorder places them
                // after the source's picture set, bounded by the bindings the picture set leaves free.
                if (pass_head.entry != nullptr) {
                    const std::uint32_t slot_capacity = detail::kFullscreenSamplerBindings - used;
                    planner_.resolveImports(pass_head.entry->inputs, slot_capacity, head, plan, packet.refusal, resolve_context);
                }
                continue;
            }
            if (description.batches != nullptr) {
                planner_.planBatchPacket(description, pass_draw, head_program, pass_head.target.compatibility(), head, packet, packet.refusal, resolve_context);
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
    // ONE batch barrier command makes every staged stream copy visible to vertex/index input after all head uploads.
    owner_.caches.geometry().finishFrameHeadUploads(commands_, uploadBatch(), cache_lock, &workspace_.tally);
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
        owner_.windows.pump(*window_body);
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
    switch (claimPasses(frame, resolvePresenter(present_to), PassMode::Record, run.claims(), workspace_.head, workspace_.recording)) {
    case PassWalk::DeviceLost:
        // The one loss report already said why (see noteDeviceLost): nothing can run on a lost device.
        return PresentOutcome::Lost;
    case PassWalk::Nothing:
        if (!workspace_.recording.refused_pass && episodes_[FrameCause::NoRunnablePass].shouldReport()) {
            owner_.report(deviceDiagnostic(DiagnosticSeverity::Info,
                                          DiagnosticCategory::UnsupportedRequest,
                                          contentRefusalCode(ContentRefusalCause::NoRunnablePass),
                                          u8"vk: the frame had no pass this backend can run (off-screen targets and host windows are "
                                          u8"served); nothing was submitted"));
        }
        // THE WALK RETURNED THE WINDOW'S IMAGE AND WITHDREW THE PROMISE (see claimPasses): a frame that claims no pass
        // has nothing to present, so the answer is `Skipped` - and it is read from the promise like every other
        // frame-level answer after the acquire, so the two cannot disagree.
        return workspace_.recording.unrunOutcome();
    case PassWalk::Ready: break;
    }
    episodes_[FrameCause::NoRunnablePass].rearm(); // a pass ran: the "nothing I can run" episode is over
    if (!workspace_.recording.claim_refused) {
        claim_conflicts_.clear(); // no pass lost its target this frame: the conflict episode is over
    }

    if (!recordFrame(run)) {
        return workspace_.recording.unrunOutcome();
    }
    const bool completed = submitFrame(run);
    return presentFrame(completed);
}

bool FrameDriver::packBatchFrame()
{
    FrameHead& head = workspace_.head;
    std::size_t record_count = 0U;
    std::size_t indexed_command_count = 0U;
    std::size_t draw_command_count = 0U;
    for (const FrameHead::Pass& pass : head.passes()) {
        if (pass.draw == nullptr) {
            continue;
        }
        const std::span<const FrameHead::Packet> packets = pass.packets();
        for (std::size_t packet_index = 0U; packet_index < pass.draw->packets.size() && packet_index < packets.size(); ++packet_index) {
            const DrawPacket& description = pass.draw->packets[packet_index];
            if (description.batches == nullptr) {
                continue;
            }
            const FrameHead::Packet& packet = packets[packet_index];
            for (const FrameHead::BatchRun& run : packet.batchRuns()) {
                if (run.record_count == 0U || run.batch_plan >= packet.batchPlans().size()) {
                    continue;
                }
                const FrameHead::BatchPlan& plan = packet.batchPlans()[run.batch_plan];
                if (!plan.batch_abi || plan.pipeline == VK_NULL_HANDLE) {
                    continue;
                }
                record_count += run.record_count;
                if (run.indexed) {
                    indexed_command_count += run.record_count;
                }
                else {
                    draw_command_count += run.record_count;
                }
            }
        }
    }
    if (record_count == 0U) {
        return true;
    }
    const DeviceFacts* const facts = owner_.facts();
    const BatchRecordBufferLayout record_layout = facts != nullptr ? batchRecordBufferLayout(*facts) : BatchRecordBufferLayout{};
    if (record_layout.records_per_chunk == 0U || record_layout.chunk_bytes == 0U) {
        return false;
    }
    const std::size_t chunk_count = (record_count + record_layout.records_per_chunk - 1U) / record_layout.records_per_chunk;
    // A single-chunk frame needs no trailing chunk padding: its descriptor range is clamped to the buffer capacity
    // (see FrameScratch::batchSetFor). A frame spanning several dynamic chunks pads the record region to whole chunks
    // so every dynamic offset plus the fixed chunk range stays inside the buffer.
    const VkDeviceSize records_region_bytes =
      chunk_count > 1U ? static_cast<VkDeviceSize>(chunk_count) * record_layout.chunk_bytes
                       : static_cast<VkDeviceSize>(record_count) * sizeof(vn::graphics::VineDrawBlock);
    // A dynamic storage offset is a uint32 in Vulkan; a frame that would need an offset past 4 GiB cannot bind its
    // last chunk through one descriptor and is refused rather than truncated.
    if (chunk_count > 1U &&
        static_cast<VkDeviceSize>(chunk_count - 1U) * record_layout.chunk_bytes > std::numeric_limits<std::uint32_t>::max())
    {
        return false;
    }
    FrameScratch::BatchFrameLayout layout;
    if (!scratch_.beginBatchData(records_region_bytes, indexed_command_count, draw_command_count, layout) ||
        layout.staging == nullptr)
    {
        return false;
    }
    std::byte* const records_base = layout.staging + layout.records_offset;
    std::byte* const indexed_base = layout.staging + layout.indexed_commands_offset;
    std::byte* const draw_base    = layout.staging + layout.draw_commands_offset;
    const std::size_t record_stride = sizeof(vn::graphics::VineDrawBlock);
    if (records_region_bytes > record_count * record_stride) {
        std::memset(records_base + record_count * record_stride, 0, static_cast<std::size_t>(records_region_bytes - record_count * record_stride));
    }
    std::size_t record_cursor  = 0U;
    std::size_t indexed_cursor = 0U;
    std::size_t draw_cursor    = 0U;

    for (FrameHead::Pass& pass : head.passes()) {
        if (pass.draw == nullptr) {
            continue;
        }
        const std::span<FrameHead::Packet> packets = pass.packets();
        for (std::size_t packet_index = 0U; packet_index < pass.draw->packets.size() && packet_index < packets.size(); ++packet_index) {
            const DrawPacket& description = pass.draw->packets[packet_index];
            if (description.batches == nullptr) {
                continue;
            }
            FrameHead::Packet& packet = packets[packet_index];
            const std::span<const vn::graphics::DrawBatchRecord> records = description.batches->records();
            for (FrameHead::BatchRun& run : packet.batchRuns()) {
                if (run.record_count == 0U || run.batch_plan >= packet.batchPlans().size()) {
                    continue;
                }
                FrameHead::BatchPlan& plan = packet.batchPlans()[run.batch_plan];
                if (!plan.batch_abi || plan.pipeline == VK_NULL_HANDLE) {
                    continue;
                }
                const VkDeviceSize expected_offset = record_layout.chunkOffsetForSlot(record_cursor);
                if (run.record_buffer_offset != expected_offset) {
                    return false; // planner and pack disagree on the chunk split
                }
                const std::size_t first_command = run.indexed ? indexed_cursor : draw_cursor;
                for (std::uint32_t offset = 0U; offset < run.record_count; ++offset) {
                    const std::size_t record_index = static_cast<std::size_t>(run.record_begin) + offset;
                    if (record_index >= records.size() || record_index >= packet.recordPlans().size()) {
                        continue;
                    }
                    FrameHead::RecordPlan& record_plan = packet.recordPlans()[record_index];
                    if (record_plan.geometry_plan == FrameHead::kNoGeometryPlan) {
                        continue;
                    }
                    const std::size_t   global_slot = record_cursor++;
                    const std::uint32_t slot        = record_layout.localSlot(global_slot);
                    const vn::graphics::DrawBatchRecord& record = records[record_index];
                    const vn::math::Mat4d model_view = description.view.camera.view * record.model_matrix;
                    vn::graphics::VineDrawBlock block{};
                    (void)vn::graphics::packDrawBlock(record.model_matrix, model_view, record.opacity, plan.resolved.state.pointSize, block);
                    std::memcpy(records_base + global_slot * record_stride, &block, sizeof(block));
                    if (run.indexed) {
                        VkDrawIndexedIndirectCommand command{};
                        command.indexCount    = record_plan.index_count;
                        command.instanceCount = 1U;
                        command.firstIndex    = record_plan.first_index;
                        command.vertexOffset  = 0;
                        command.firstInstance = slot;
                        std::memcpy(indexed_base + indexed_cursor * sizeof(command), &command, sizeof(command));
                        ++indexed_cursor;
                    }
                    else {
                        VkDrawIndirectCommand command{};
                        command.vertexCount   = record_plan.vertex_count;
                        command.instanceCount = 1U;
                        command.firstVertex   = 0U;
                        command.firstInstance = slot;
                        std::memcpy(draw_base + draw_cursor * sizeof(command), &command, sizeof(command));
                        ++draw_cursor;
                    }
                }
                run.command_offset = run.indexed
                                       ? layout.indexed_commands_offset + static_cast<VkDeviceSize>(first_command) * sizeof(VkDrawIndexedIndirectCommand)
                                       : layout.draw_commands_offset + static_cast<VkDeviceSize>(first_command) * sizeof(VkDrawIndirectCommand);
            }
        }
    }
    // Count and fill must agree exactly: a run whose count names commands that were not written would make the GPU
    // read uninitialised indirect data. Refuse the frame instead of issuing a partial run.
    if (record_cursor != record_count || indexed_cursor != indexed_command_count || draw_cursor != draw_command_count) {
        return false;
    }
    scratch_.commitBatchData(commands_, &workspace_.tally);
    frame_batch_buffer_ = scratch_.batchDataBuffer();
    frame_batch_set_    = scratch_.batchSetFor(record_layout.chunk_bytes);
    return frame_batch_set_ != VK_NULL_HANDLE;
}

bool FrameDriver::recordFrame(FrameRun& run)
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
        workspace_.recording.giveBackWindowImage();
        return false;
    }

    // A FRAME AND EVERY PASS IN IT ARE NAMED TO A CAPTURE TOOL (see Device::debugMarkers and DeviceCore::beginLabel):
    // without labels a RenderDoc/NSight frame is one anonymous command stream, and every name needed is already here
    // (the frame's own pass names). The frame's region opens here, so the head's texture uploads are inside it too.
    constexpr float kFrameLabelColor[4]{ 0.28F, 0.47F, 0.86F, 1.0F };
    workspace_.recording.frame_labelled = owner_.beginLabel(commands_, u8"vk frame", kFrameLabelColor);
    if (workspace_.recording.frame_labelled) {
        ++debug_labels_;
    }

    // THE DEVICE CLOCK OPENS HERE (see FrameTiming): the reset is legal outside a rendering instance, which is where this
    // is, and the pair is closed before the buffer ends below. SAMPLED, not every frame (see kTimestampSampleFrames).
    // ONE QUERY PER PASS BOUNDARY, beside the frame's own pair (see FrameClock / PassTiming): a boundary is the END of a
    // pass and is written at `ALL_COMMANDS`; the clock owns the pool growth, cadence and this frame's start stamp.
    const std::uint32_t pass_count = static_cast<std::uint32_t>(workspace_.head.passes().size());
    workspace_.recording.per_pass_clock = clock_.beginFrame(commands_, 2U + pass_count);

    // FROM HERE THE FRAME MAY RECORD UPLOADS, so the run owns their settlement: every exit below either states the
    // queue's verdict or lets the run settle `Refused` (see FrameRun::settleUploadBatch).
    run.armUploadBatch();
    // THE HEAD RESOLVES EVERY PLAN AND RECORDS EVERY UPLOAD (see resolveFrameHead): one hold of the cache lock, and the
    // recording below uses only the values it produced - so it takes no lock and names no cache entry. This runs
    // BEFORE the ring is sized because the resolved plans are what say which material keys and content draws this
    // frame will actually record; the cache lock is released before beginFrame can grow the ring.
    resolveFrameHead(workspace_.head, workspace_.admissions);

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
    slice_counts.material_slices = workspace_.head.materials().size();
    for (const FrameHead::Pass& pass : workspace_.head.passes()) {
        if (pass.draw == nullptr) {
            continue;
        }
        const std::span<const FrameHead::Packet> packets = pass.packets();
        for (std::size_t packet_index = 0U; packet_index < pass.draw->packets.size(); ++packet_index) {
            const vn::graphics::DrawPacket& description = pass.draw->packets[packet_index];
            if (!vn::graphics::packetDraws(description)) {
                continue;
            }
            if (description.kind == vn::graphics::DrawKind::Fullscreen) {
                ++slice_counts.packet_slices;
                continue;
            }
            if (description.batches != nullptr) {
                const FrameHead::Packet& packet = packets[packet_index];
                if (!packet.fallbackPlans().empty() || !packet.batchRuns().empty()) {
                    ++slice_counts.packet_slices;
                }
                for (const FrameHead::DrawPlan& plan : packet.fallbackPlans()) {
                    if (plan.pipeline != VK_NULL_HANDLE) {
                        ++slice_counts.draw_slices;
                    }
                }
                continue;
            }
            ++slice_counts.packet_slices;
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
    recorder_.beginFrame(workspace_.head.materials().size());
    frame_batch_buffer_ = VK_NULL_HANDLE;
    frame_batch_set_    = VK_NULL_HANDLE;
    if (!packBatchFrame()) {
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                       DiagnosticCategory::SubmissionFailed,
                                       u8"vk.frame.batch_failed",
                                       u8"vk: the frame's batch draw records could not be staged; the frame was skipped"));
        rewindUnrunFrame();
        run.settleUploadBatch(ContentBatchVerdict::Refused);
        return false;
    }
    // The pass count was taken from the frame's shape above (a pass whose draws were all skipped is still a pass
    // that ran); what the loop below adds is the draw packets this backend actually recorded.

    const std::span<const FrameHead::Pass> passes = workspace_.head.passes();
    for (std::size_t pass_index = 0; pass_index < passes.size(); ++pass_index) {
        recordPass(passes[pass_index], pass_index);
    }
    if (!workspace_.recording.content_refused) {
        episodes_[FrameCause::Content].rearm(); // every draw the frame named was recorded: the episode is over
    }
    if (!workspace_.recording.lights_dropped) {
        episodes_[FrameCause::LightsDropped].rearm(); // every draw's lights fit the block: the light-overflow episode is over
    }

    // THE PRESENT TRANSITION, after the window's last pass and before the command buffer ends: every window pass
    // stores into COLOR_ATTACHMENT_OPTIMAL, and vkQueuePresentKHR reads PRESENT_SRC_KHR.
    if (workspace_.recording.window_acquired && workspace_.recording.window != nullptr) {
        workspace_.recording.window->recordPresentTransition(commands_, &workspace_.tally);
    }

    if (workspace_.recording.per_pass_clock) {
        // THE FRAME'S END waits for everything, like every other boundary: what follows the last pass (the present
        // transition, the frame's own tail) belongs to no pass - the honest split, because no pass asked for it.
        clock_.writeEnd(commands_);
    }
    if (workspace_.recording.frame_labelled) {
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
        run.settleUploadBatch(ContentBatchVerdict::Refused);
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
    const VkSemaphore wait_semaphore   = workspace_.recording.window_acquired ? workspace_.recording.window->imageAvailableSemaphore() : VK_NULL_HANDLE;
    const VkSemaphore signal_semaphore = workspace_.recording.window_acquired ? workspace_.recording.window->renderFinishedSemaphore() : VK_NULL_HANDLE;
    if (!ensureCompletionFence()) {
        // THE FRAME NEVER REACHED THE QUEUE: the same answer as a refused submit - the recorded layouts are rewound,
        // the window's image is given back and the batch's copies are refused (nothing was filled), so a later frame
        // uploads again instead of reusing pending entries the discarded command buffer never copied. Without this a
        // failed fence allocation would leak an image hold and keep the layout records advanced.
        reportFenceFailure(u8"vk: the frame's completion fence could not be created; the frame was not submitted and the copies it recorded never ran");
        rewindUnrunFrame();
        run.settleUploadBatch(ContentBatchVerdict::Refused);
        return false;
    }
    const SubmissionOutcome result =
        owner_.queueService().submitAndWait(commands_, completion_, wait_semaphore, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, signal_semaphore);
    if (!result.fence_usable && completion_ != VK_NULL_HANDLE) {
        retired_fences_.push_back(completion_);
        completion_ = VK_NULL_HANDLE;
    }
    run.workspace.submitted = result.submitted;
    if (result.submitted) {
        ++books_.progress.submitted;
    }
    if (result.completed) {
        ++books_.progress.completed;
        // THE PAIR IS READABLE NOW (the fence says the frame ran): one read, one value, and the report carries it as
        // the frame's device time (see FrameTiming). THE FIELD OPENED DISENGAGED (see where the books open), and this
        // read is the only thing that engages it - so a frame the timestamps did not sample, and a read the driver would
        // not answer, both stay absent rather than repeating a number this frame never measured.
        if (std::optional<vn::graphics::FrameTiming> timing = readPassTimings(static_cast<std::uint32_t>(workspace_.head.passes().size()))) {
            books_.timing = std::move(*timing);
        }
    }
    // THE FILL IS PROVABLY COMPLETE (ResidencyClaims rule 2): every geometry this frame uploaded becomes usable by
    // every driver. A frame the fence did not complete publishes nothing - its claim is withdrawn when `workspace_.admissions`
    // dies at the end of this call, so no key is left Uploading (`P1`).
    if (result.completed) {
        workspace_.admissions.publishAll();
    }
    // THE THREE-VALUED VERDICT: refused means the queue admitted nothing; unproven means an accepted submit whose
    // wait failed and whose staging must stay quarantined beyond driver teardown. A completed frame's fills are
    // published before the batch settles; a frame that did not run is rewound first, then settled.
    if (result.completed) {
        run.settleUploadBatch(ContentBatchVerdict::Completed);
        return true;
    }
    // THE FRAME DID NOT RUN, SO ITS COMMANDS MOVED NOTHING: the same rewind the end-of-buffer failure takes (see
    // rewindUnrunFrame). A submit that failed wrote no pixel; a fence that failed may have written some, and treating
    // it as "did not run" is the SAFE reading - `Undefined` discards content instead of loading a picture nobody can
    // vouch for.
    rewindUnrunFrame();
    run.settleUploadBatch(result.submitted ? ContentBatchVerdict::Unproven : ContentBatchVerdict::Refused);
    // A LOST DEVICE GETS ITS OWN SENTENCE, ONCE (see noteDeviceLost); the generic one is for the failures a retry can
    // still fix, which is the difference that matters to a host.
    if (!result.lost) {
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::SubmissionFailed,
                                      u8"vk.frame.did_not_complete",
                                      u8"vk: the frame's command buffer did not run to completion"));
    }
    return false;
}

std::optional<vn::graphics::FrameTiming> FrameDriver::readPassTimings(const std::uint32_t pass_count)
{
    return clock_.read(workspace_.head, pass_count, owner_);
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
    if (workspace_.recording.window_lost) {
        outcome = PresentOutcome::Lost;
    }
    else if (workspace_.recording.picture_owed && workspace_.recording.window != nullptr) {
        outcome = completed ? workspace_.recording.window->present() : workspace_.recording.unrunOutcome();
        if (outcome == PresentOutcome::Presented) {
            ++books_.progress.presented;
        }
    }
    return outcome;
}

void FrameDriver::reportReentry(const char8_t* const sentence)
{
    if (!episodes_[FrameCause::FrameReentry].shouldReport()) {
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
    std::vector<MovedLayout>& moved_layouts = workspace_.recording.moved_layouts;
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
        const std::span<const VkImage> sampled_pictures = sampled.colors.pictureImages();
        if (sampled_pictures.size() > detail::kFullscreenSamplerBindings) {
            continue; // the recorder refuses a source wider than the ABI's sampler bindings (ContentDraw::recordFullscreen)
        }
        std::array<VkImageMemoryBarrier2, kMaxColorAttachments> sampled_moves{};
        BarrierBatch                                            sampled_batch(owner_.device_table, commands_, sampled_moves, &workspace_.tally);
        std::span<ImageLayout> sampled_layouts = sampled.colors.pictureLayouts();
        for (std::size_t index = 0; index < sampled_pictures.size(); ++index) {
            const ImageLayout previous = sampled_layouts[index];
            if (!sampled_batch.move(sampled_pictures[index], sampled_layouts[index], ImageLayout::ShaderReadOnly, VK_IMAGE_ASPECT_COLOR_BIT)) {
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
        if (sampled.desc.sampled_depth && sampled_pictures.size() < detail::kFullscreenSamplerBindings &&
            sampled.depthPicture() != VK_NULL_HANDLE) {
            const ImageLayout previous = sampled.depthPictureLayout();
            if (previous != ImageLayout::ShaderReadOnly) {
                // THE REWIND LOG (see rewindUnrunFrame), the depth half: the record is reached through the accessors
                // because a resolved or borrowed picture is not this target's field (see MovedLayout).
                moved_layouts.push_back(MovedLayout{ &sampled, 0U, true, previous });
                (void)sampled.transitionDepthPicture(owner_.device_table, commands_, ImageLayout::ShaderReadOnly, &workspace_.tally);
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
            (void)sampled.transitionDepthPicture(owner_.device_table, commands_, ImageLayout::ShaderReadOnly, &workspace_.tally);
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
        target.isWindow() ? workspace_.recording.window_written : workspace_.recording.targetWritten(target.targetRecord());
    const bool preserve = target.isMultisampled()
                              ? written_this_frame
                              : (target.isWindow() ? workspace_.recording.window_written : target.holdsPicture());
    const PassAttachmentOps                              ops =
        resolveAttachmentOps(preserve, draw.attachment_policy.has_value() ? &*draw.attachment_policy : nullptr, color_ops, target.colorCount());

    // A BORROWED DEPTH'S LAYOUT RECORD BELONGS TO THE LENDER, and `target.begin` writes it to DepthAttachment:
    // log the lender's previous value BEFORE the pass opens, so a frame that never reaches the queue puts it back
    // exactly (see rewindUnrunFrame). The borrower's own reset cannot do it: the record is not its own.
    if (TargetObjects* const lender = target.borrowedDepthLender(); lender != nullptr) {
        const ImageLayout previous = lender->depthPictureLayout();
        if (previous != ImageLayout::DepthAttachment) {
            workspace_.recording.moved_layouts.push_back(MovedLayout{ lender, 0U, true, previous });
        }
    }
    // THE SET OWNS THE TRANSITIONS AND THE INSTANCE (see PassTarget::begin): the layouts each attachment is in are the
    // owner's bookkeeping, so the recorder cannot disagree with them.
    target.begin(owner_.device_table, commands_, ops, &workspace_.tally);
    if (target.isWindow()) {
        workspace_.recording.window_written = true; // from here on, a later window pass keeps what this one draws
    }
    else if (target.isMultisampled()) {
        workspace_.recording.noteTargetWritten(target.targetRecord()); // this frame's samples exist from here on
    }
    // WHAT THIS PASS RECORDS WITH (see DrawScope): the command buffer, its rectangle, the frame's head and the map it
    // samples - stated once per pass instead of once per draw.
    const ShadowSource           shadow = pass_run.shadow;
    const ContentDraw::DrawScope scope  = ContentDraw::DrawScope::forPass(commands_, target.extent(), workspace_.head, shadow, draw);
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
        workspace_.recording.lights_dropped = true;
        if (!episodes_[FrameCause::LightsDropped].shouldReport()) {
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
        else if (description.batches != nullptr) {
            recorder_.recordBatchPacket(scope,
                                        description,
                                        packet.batchPlans(),
                                        packet.batchRuns(),
                                        packet.fallbackDraws(),
                                        packet.fallbackPlans(),
                                        frame_batch_buffer_,
                                        frame_batch_set_,
                                        &refusal,
                                        &lights);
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
    if (workspace_.recording.per_pass_clock) {
        clock_.writePassBoundary(commands_, static_cast<std::uint32_t>(pass_index));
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
    const std::vector<MovedLayout>& moved_layouts = workspace_.recording.moved_layouts;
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
        else if (std::span<ImageLayout> layouts = moved.images->colors.pictureLayouts(); moved.color_index < layouts.size()) {
            layouts[moved.color_index] = moved.previous;
        }
    }
    for (const FrameHead::Pass& item : workspace_.head.passes()) {
        // A WINDOW PASS OWES NOTHING HERE: its image is given back below, and the next acquire states its own
        // starting layout (see PassTarget::rewind).
        item.target.rewind();
    }
    workspace_.recording.giveBackWindowImage();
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
            if (episodes_[FrameCause::PrepareForeignTarget].shouldReport()) {
                owner_.report(deviceDiagnostic(DiagnosticSeverity::Warning,
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"vk.window.foreign_target",
                                              u8"vk: a frame named a surface target this device did not hand out; nothing was prepared"));
            }
            return PrepareReport{ PrepareReport::Outcome::Refused };
        }
        episodes_[FrameCause::PrepareForeignTarget].rearm(); // the frame named a target this device handed out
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
    (void)claimPasses(frame, window, PassMode::Prepare, run.claims(), workspace_.head, workspace_.recording);

    // THE BATCH IS OPENED BEFORE THE HEAD RESOLVES, because the head RECORDS the copies (see resolveFrameHead): a
    // buffer-to-image copy and its transition may not be recorded inside a rendering instance, and a warm-up's only
    // command buffer is this one. A frame nothing can be built for never begins it.
    bool batch_open{ false };
    if (!workspace_.head.passes().empty()) {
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
        // FROM HERE THE WARM-UP MAY RECORD UPLOADS: arm the run's single settlement before the head records anything,
        // so every exit after this point (including an exception-free early return) settles the batch through FrameRun.
        run.armUploadBatch();
        // THE SAME RESOLUTION A RECORDED FRAME RUNS (see resolveFrameHead): programs, streams, pipelines and every
        // texture upload, so the frame that follows finds all of it resident and records nothing.
        resolveFrameHead(workspace_.head, workspace_.admissions);
        // WHAT THE HEAD COULD NOT RESOLVE IS REPORTED HERE, the way the frame path reports it where the draw is.
        for (const FrameHead::Pass& pass_head : workspace_.head.passes()) {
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
    std::optional<ContentBatchVerdict> warmup_verdict = ContentBatchVerdict::Completed;
    if (batch_open) {
        warmup_verdict = submitWarmupBatch(run);
    }
    if (warmup_verdict.has_value()) {
        transfers_completed = *warmup_verdict == ContentBatchVerdict::Completed;
        run.settleUploadBatch(*warmup_verdict);
    }
    else {
        transfers_completed = false;
        run.settleUploadBatch(ContentBatchVerdict::Refused);
    }

    // THE WARM-UP'S FILL IS PROVABLY COMPLETE (ResidencyClaims rule 2): publish every geometry it built. A batch with
    // zero work submits nothing, and nothing was pending - the fills were host copies - so that path publishes too.
    if (transfers_completed) {
        workspace_.admissions.publishAll();
    }

    // WHAT THIS CALL BUILT, not what is resident: a second prepare of an unchanged frame answers zeros (see
    // PrepareReport). `uploads` counts BOTH kinds FrameUploads reports - the streams this call uploaded and the
    // textures it made resident (see ADR-2026-11-14). `sets` stays 0 because no descriptor set outlives a frame here.
    if (!workspace_.recording.content_refused) {
        episodes_[FrameCause::Content].rearm(); // every draw the call named was prepared: the episode is over
    }
    if (!workspace_.recording.claim_refused) {
        claim_conflicts_.clear(); // no pass lost its target this preparation: the conflict episode is over
    }
    const ContentTotals after = contentNumbers();
    report.halves             = after.program_builds - run.workspace.content_before.program_builds;
    report.pipelines          = after.pipeline_builds - run.workspace.content_before.pipeline_builds;
    report.uploads            = (after.stream_builds - run.workspace.content_before.stream_builds) + (after.texture_builds - run.workspace.content_before.texture_builds);
    return report;
}

std::optional<ContentBatchVerdict> FrameDriver::submitWarmupBatch(FrameRun& run)
{
    if (owner_.device_table.vkEndCommandBuffer(commands_) != VK_SUCCESS) {
        // THE BUFFER NEVER CLOSED, so whatever it recorded never ran - and it cannot be recorded again: the copies were
        // already recorded against entries this call made resident. Said plainly, because "the next frame uploads it
        // again" would be a promise the revision check does not keep.
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::SubmissionFailed,
                                      u8"vk.prepare.batch_not_closed",
                                      u8"vk: the preparation's transfer batch could not be closed; the copies it recorded never ran"));
        return std::nullopt;
    }
    if (!owner_.caches.hasPendingUploads(uploadBatch())) {
        // ZERO WORK, ZERO SUBMIT: an unchanged frame records no copy, so there is nothing to run and nothing is
        // submitted - the property a second prepare of the same frame is observed by (see ADR-2026-11-14).
        return ContentBatchVerdict::Completed;
    }
    if (!ensureCompletionFence()) {
        reportFenceFailure(u8"vk: the preparation's completion fence could not be created; its transfer batch was not submitted and the copies it recorded never ran");
        return ContentBatchVerdict::Refused;
    }
    const SubmissionOutcome result = owner_.queueService().submitAndWait(commands_, completion_);
    if (!result.fence_usable && completion_ != VK_NULL_HANDLE) {
        retired_fences_.push_back(completion_);
        completion_ = VK_NULL_HANDLE;
    }
    run.workspace.submitted = result.submitted;
    const ContentBatchVerdict verdict = result.completed ? ContentBatchVerdict::Completed
                                        : !result.submitted ? ContentBatchVerdict::Refused
                                                            : ContentBatchVerdict::Unproven;
    if (verdict != ContentBatchVerdict::Completed && !result.lost) {
        owner_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::SubmissionFailed,
                                      u8"vk.prepare.batch_not_run",
                                      u8"vk: the preparation's transfer batch did not run (the queue refused it); the images it "
                                      u8"was going to fill were never written"));
    }
    return verdict;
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
        noteResidency(ledger);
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
