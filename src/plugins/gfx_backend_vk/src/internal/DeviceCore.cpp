#include <vine/backend_vk/internal/DeviceCore.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <vine/backend_vk/internal/FrameDriver.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/// @brief The size a Probe device's own window comes up at (the reference backend's own default: 640x360).
constexpr int kProbeWindowWidth  = 640;
constexpr int kProbeWindowHeight = 360;

/**
 * @brief Spells a byte count the way a host reads it: "3.2 MiB", "512 KiB", "900 B".
 *
 * @details
 * - ONE DECIMAL FOR MiB is enough to tell 3.2 from 3.9, and the arithmetic is integer-only (`tenths`), so the sentence
 *   is exact and does not depend on a formatting library's rounding.
 *
 * @param bytes The count to spell.
 * @return The count as text.
 */
vn::String bytesText(const VkDeviceSize bytes)
{
    constexpr VkDeviceSize kKiB = 1024U;
    constexpr VkDeviceSize kMiB = 1024U * 1024U;
    if (bytes >= kMiB) {
        const std::uint64_t tenths = (static_cast<std::uint64_t>(bytes) * 10U + kMiB / 2U) / kMiB;
        return vn::String::number(tenths / 10U) + vn::String(u8".") + vn::String::number(tenths % 10U) + vn::String(u8" MiB");
    }
    if (bytes >= kKiB) {
        return vn::String::number((bytes + kKiB / 2U) / kKiB) + vn::String(u8" KiB");
    }
    return vn::String::number(bytes) + vn::String(u8" B");
}

/**
 * @brief Spells a `VkResult` so a sentence can name the driver's own answer instead of guessing.
 *
 * @details
 * - A HOST ACTS ON THE DIFFERENCE between `VK_ERROR_OUT_OF_DEVICE_MEMORY` (release content) and
 *   `VK_ERROR_TOO_MANY_OBJECTS` (a device limit, nothing to release) - so the number the driver returned is part of
 *   the report, not a detail for a debugger. The list covers what this backend can meet; anything else is said as
 *   unlisted rather than silently numbered.
 *
 * @param result The result to spell.
 * @return The result's Vulkan spelling, or a statement that it is not in this list.
 */
const char8_t* resultText(const VkResult result) noexcept
{
    switch (result) {
    case VK_SUCCESS: return u8"VK_SUCCESS";
    case VK_ERROR_DEVICE_LOST: return u8"VK_ERROR_DEVICE_LOST";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return u8"VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return u8"VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_TOO_MANY_OBJECTS: return u8"VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_FRAGMENTED_POOL: return u8"VK_ERROR_FRAGMENTED_POOL";
    case VK_ERROR_INITIALIZATION_FAILED: return u8"VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_MEMORY_MAP_FAILED: return u8"VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_UNKNOWN: return u8"VK_ERROR_UNKNOWN";
    default: return u8"a VkResult this backend does not name";
    }
}

/**
 * @brief Builds the sentence one memory refusal becomes (see DeviceCore::noteMemoryRefusal).
 *
 * @details
 * - THE NUMBERS A HOST CAN ACT ON: what was asked, which memory type served it, the driver's own result, and what the
 *   pool holds right now. "Device memory could not be allocated" sends a host looking for a debugger; "3.2 MiB of
 *   device-local memory (type 2) could not be allocated: VK_ERROR_OUT_OF_DEVICE_MEMORY; the pool holds 64.0 MiB
 *   reserved, 61.2 MiB in use" sends it looking for content to release.
 *
 * @param what   What the pool was doing, as a phrase ("the device is out of memory").
 * @param report The pool's account of the refusal.
 * @return The sentence.
 */
vn::String memoryRefusalSentence(const char8_t* what, const MemoryRefusalReport& report)
{
    // A REFUSAL ABOUT A BUFFER SPEAKS IN BUFFERS (see MemoryRefusal::BeyondBufferLimit): its bytes are a buffer's size,
    // not a slice of memory, and the ceiling it names is the buffer ceiling.
    const bool buffer_limit = report.refusal == MemoryRefusal::BeyondBufferLimit;
    vn::String sentence     = vn::String(u8"vk: ") + vn::String(what);
    if (report.requested_bytes > 0U) {
        sentence += vn::String(u8": ") + bytesText(report.requested_bytes) +
                    (buffer_limit ? u8"" : (report.usage == MemoryUsage::DeviceLocal ? u8" of device-local memory" : u8" of host-visible memory"));
        if (report.type_index != kNoMemoryType) {
            sentence += vn::String(u8" (type ") + vn::String::number(report.type_index) + u8")";
        }
        if (report.driver_result != VK_SUCCESS) {
            sentence += vn::String(u8" was refused by ");
            sentence += resultText(report.driver_result);
        }
        else {
            sentence += buffer_limit ? u8" could not be created" : u8" could not be allocated";
        }
        if (report.limit_bytes > 0U) {
            // THE CEILING THE REQUEST BROKE (see MemoryRefusal::BeyondAllocationLimit / BeyondBufferLimit): a number the
            // host can compare its resource against, not an adjective.
            sentence += buffer_limit ? vn::String(u8"; the largest buffer this device can create is ")
                                     : vn::String(u8"; the largest allocation this device can create is ");
            sentence += bytesText(report.limit_bytes);
        }
    }
    else if (report.driver_result != VK_SUCCESS) {
        sentence += vn::String(u8": ");
        sentence += resultText(report.driver_result);
    }
    sentence += vn::String(u8"; the pool holds ") + bytesText(report.stats.reserved_bytes) + u8" reserved, " + bytesText(report.stats.used_bytes) + u8" in use";
    if (report.stats.free_bytes > 0U) {
        // THE ROOM THAT COULD NOT BE USED (see MemoryStats): a refusal while the pool holds free bytes means the room
        // is too shredded, which is a different repair from "the heap really is full".
        sentence += vn::String(u8" and ") + bytesText(report.stats.free_bytes) + u8" free (largest run " + bytesText(report.stats.largest_free_run) + u8")";
    }
    return sentence;
}

} // namespace

DeviceCore::~DeviceCore() = default;

void DeviceCore::reportHostReentry(const char8_t* verb)
{
    bool first = false;
    {
        const std::lock_guard<std::mutex> reentry_held(reentry_mutex);
        first = host_reentry_report.shouldReport();
    }
    if (!first) {
        return;
    }
    report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Error,
                            vn::graphics::DiagnosticCategory::PassProtocolViolation,
                            u8"vk.device.reentry",
                            vn::String(u8"vk: ") + vn::String(verb) +
                                u8" was called from inside a frame body (a hook or a sink called back into "
                                u8"the device); it did nothing - the verb needs the frames in flight to "
                                u8"end, so ask between frames"));
}

bool DeviceCore::noteDeviceLost(const VkResult result, const char* what)
{
    if (result != VK_ERROR_DEVICE_LOST) {
        return false;
    }
    device_lost = true;
    bool first  = false;
    {
        const std::lock_guard<std::mutex> held(loss_mutex);
        first = device_lost_report.shouldReport();
    }
    if (first) {
        // THE SENTENCE SAYS WHAT TO DO, not only what happened: this is the one failure a retry cannot fix.
        const std::string sentence = std::string("vk: ") + (what != nullptr ? what : "a device call") +
                                     " answered VK_ERROR_DEVICE_LOST; this session cannot continue - rebuild it with "
                                     "shutdown() and initialize()";
        report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Error,
                                vn::graphics::DiagnosticCategory::SubmissionFailed,
                                u8"vk.session.device_lost",
                                vn::String::fromUtf8(sentence)));
    }
    return true;
}

void DeviceCore::noteMemoryRefusal(const MemoryRefusalReport& account)
{
    if (account.refusal == MemoryRefusal::Ok) {
        // THE EPISODES END WHERE THE CONDITION ENDS: an allocation that worked says the pool can allocate again, which
        // is the moment each of these conditions is observed to be over (the repository's ReportOnce rule).
        memory_reports.rearmAll();
        return;
    }

    // ONE CASE PER CLASS, because each has a different repair - and because an episode that covered two classes would
    // swallow the second. Each carries its own STABLE CODE (`vk.memory.*`), which is what a host or a test matches on;
    // the category is the coarse class beside it.
    switch (account.refusal) {
    case MemoryRefusal::Ok: return; // handled above; kept so the switch stays exhaustive without a default
    case MemoryRefusal::DeviceLost:
        // THE SAME FACT AS A LOST SUBMIT, so it takes the same path: initialized() stops answering true, later frames
        // are skipped without touching the device, and the session's ONE sentence names the call that saw it.
        (void)noteDeviceLost(account.driver_result, "vkAllocateMemory");
        return;
    case MemoryRefusal::OutOfMemory:
        if (memory_reports.out_of_memory.shouldReport()) {
            report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Warning,
                                    vn::graphics::DiagnosticCategory::ResourcePressure,
                                    u8"vk.memory.out_of_memory",
                                    memoryRefusalSentence(memoryRefusalClause(account.refusal), account)));
        }
        return;
    case MemoryRefusal::BeyondAllocationLimit:
        if (memory_reports.beyond_allocation_limit.shouldReport()) {
            // AN UNSUPPORTED REQUEST, NOT PRESSURE: no released content makes a resource shorter, so this is answered
            // like `NoType` - the content cannot exist on this device as it is stated, and the sentence carries the
            // ceiling so a host can compare its resource against a number instead of an adjective.
            report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Warning,
                                    vn::graphics::DiagnosticCategory::UnsupportedRequest,
                                    u8"vk.memory.beyond_allocation_limit",
                                    memoryRefusalSentence(memoryRefusalClause(account.refusal), account)));
        }
        return;
    case MemoryRefusal::BeyondBufferLimit:
        if (memory_reports.beyond_buffer_limit.shouldReport()) {
            // THE SAME REPAIR AS THE ALLOCATION CEILING - the resource must shrink - and the same class for the same
            // reason; only the ceiling it names differs (and no allocation was ever asked for: the refusal happened at
            // `vkCreateBuffer`'s doorstep, see MemoryAllocator::acceptsBufferSize).
            report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Warning,
                                    vn::graphics::DiagnosticCategory::UnsupportedRequest,
                                    u8"vk.memory.beyond_buffer_limit",
                                    memoryRefusalSentence(memoryRefusalClause(account.refusal), account)));
        }
        return;
    case MemoryRefusal::DriverRefused:
        if (memory_reports.driver_refused.shouldReport()) {
            // AN ERROR, NOT A PRESSURE: nothing a host releases changes a device limit or a driver bug, so this is a
            // fact to escalate rather than a capacity to relieve.
            report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Error,
                                    vn::graphics::DiagnosticCategory::ResourcePressure,
                                    u8"vk.memory.driver_refused",
                                    memoryRefusalSentence(memoryRefusalClause(account.refusal), account)));
        }
        return;
    case MemoryRefusal::NoType:
        if (memory_reports.no_type.shouldReport()) {
            report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Warning,
                                    vn::graphics::DiagnosticCategory::UnsupportedRequest,
                                    u8"vk.memory.no_type",
                                    memoryRefusalSentence(memoryRefusalClause(account.refusal), account)));
        }
        return;
    case MemoryRefusal::InvalidRequest:
        if (memory_reports.invalid_request.shouldReport()) {
            report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Error,
                                    vn::graphics::DiagnosticCategory::ContentSkipped,
                                    u8"vk.memory.invalid_request",
                                    memoryRefusalSentence(memoryRefusalClause(account.refusal), account)));
        }
        return;
    case MemoryRefusal::NotOpen:
        if (memory_reports.not_open.shouldReport()) {
            report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Error,
                                    vn::graphics::DiagnosticCategory::InitFailed,
                                    u8"vk.memory.not_open",
                                    memoryRefusalSentence(memoryRefusalClause(account.refusal), account)));
        }
        return;
    case MemoryRefusal::Internal:
        if (memory_reports.internal.shouldReport()) {
            report(deviceDiagnostic(vn::graphics::DiagnosticSeverity::Error,
                                    vn::graphics::DiagnosticCategory::InitFailed,
                                    u8"vk.memory.internal",
                                    memoryRefusalSentence(memoryRefusalClause(account.refusal), account)));
        }
        return;
    }
}

DeviceCore::SubmissionOutcome DeviceCore::submitAndWait(const VkCommandBuffer commands,
                                                        const VkFence         fence,
                                                        const VkSemaphore     wait_semaphore,
                                                        const VkPipelineStageFlags2 wait_stage,
                                                        const VkSemaphore     signal_semaphore) noexcept
{
    // THE SUBMISSION IS THE 1.3 FORM, like every other queue-shaped statement this backend makes (see §2.7): the wait
    // stage travels ON the semaphore, so no 1.0 `VkPipelineStageFlags` is paired with a 1.3 command buffer.
    VkCommandBufferSubmitInfo command_info{};
    command_info.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command_info.commandBuffer = commands;

    VkSemaphoreSubmitInfo wait_info{};
    VkSemaphoreSubmitInfo signal_info{};
    if (wait_semaphore != VK_NULL_HANDLE) {
        wait_info.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        wait_info.semaphore = wait_semaphore;
        wait_info.stageMask = wait_stage;
    }
    if (signal_semaphore != VK_NULL_HANDLE) {
        signal_info.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signal_info.semaphore = signal_semaphore;
        // A signal's stage mask is not consulted (only a wait's is), but it must be a valid value.
        signal_info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    }

    VkSubmitInfo2 submit{};
    submit.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1U;
    submit.pCommandBufferInfos    = &command_info;
    if (wait_semaphore != VK_NULL_HANDLE) {
        submit.waitSemaphoreInfoCount = 1U;
        submit.pWaitSemaphoreInfos    = &wait_info;
    }
    if (signal_semaphore != VK_NULL_HANDLE) {
        submit.signalSemaphoreInfoCount = 1U;
        submit.pSignalSemaphoreInfos    = &signal_info;
    }

    SubmissionOutcome outcome;
    outcome.submit = [&]() {
        // THE QUEUE IS EXTERNALLY SYNCHRONIZED (see queue_submit): another driver may be submitting on its own thread
        // right now, and the lock is taken for the driver call only - the fence wait below stays outside it.
        const std::lock_guard<std::mutex> submit_held(queue_submit);
        if (takeSubmitRefusal()) {
            return VK_ERROR_OUT_OF_HOST_MEMORY; // the test door (see Device::refuseNextSubmit): a failure, not a loss
        }
        // THE SUBMISSION'S NUMBER, taken where the queue is handed the buffer (see DeviceClock): inside this lock the
        // numbers follow the order the queue sees, which is what makes "every submission up to N is complete" true.
        outcome.submission = noteSubmission();
        return device_table.vkQueueSubmit2(queue, 1U, &submit, fence);
    }();
    outcome.submitted = outcome.submit == VK_SUCCESS;
    outcome.wait      = outcome.submitted ? device_table.vkWaitForFences(device, 1U, &fence, VK_TRUE, UINT64_MAX) : outcome.submit;
    outcome.completed = outcome.wait == VK_SUCCESS;
    // ONLY A PROVEN SUBMISSION IS COMPLETION EVIDENCE: a submission the queue refused never ran (nothing it named will
    // ever execute) - its number is proven at once, or the device's watermark would wait forever for a submission that
    // does not exist; a fence that signalled is proven; a buffer the queue accepted whose fence failed may still be
    // executing, so its number stays pending - proving it here would let the park destroy images a lost device's
    // submission can still read. (A submission the queue DID take whose fence never signalled can only be a lost device,
    // and its teardown releases everything.)
    if (outcome.submission != 0 && (outcome.completed || !outcome.submitted)) {
        // THE COMPLETION EVIDENCE THE PARK QUEUE WAITS FOR (see releaseLater): this submission's GPU work is provably
        // done, so every object a release handed over while it was in flight may now go - once every earlier submission
        // is proven too, which is what the device's watermark folds (see DeviceClock).
        noteCompletion(outcome.submission);
    }
    if (outcome.completed) {
        // A FENCE IS RESET ONLY AFTER IT SIGNALED: a submission the queue refused never associated it with anything,
        // while a fence whose wait failed may still be associated with an incomplete queue command - and
        // `VUID-vkResetFences-pFences-01123` forbids resetting that one. A failed wait ends the session anyway; the
        // next initialize() creates a fresh fence.
        (void)device_table.vkResetFences(device, 1U, &fence);
    }
    if (!outcome.completed) {
        // A LOST DEVICE GETS ITS OWN SENTENCE, ONCE (see noteDeviceLost); the caller's generic refusal is for the
        // failures a retry can still fix, which is the difference that matters to a host.
        outcome.lost = noteDeviceLost(outcome.submit, "vkQueueSubmit") || noteDeviceLost(outcome.wait, "vkWaitForFences");
    }
    return outcome;
}

StagingRunResult DeviceCore::runStaging(ReadbackStaging& staging) noexcept
{
    return staging.run(queue, queue_submit);
}

void DeviceCore::releaseAllParked()
{
    caches.setRetirement({});
    const std::lock_guard<std::mutex> clock_held(clock_mutex);
    retirement.releaseAll();
}

void DeviceCore::releaseLater(std::function<void()> destroy)
{
    releaseLater(std::weak_ptr<const void>{}, std::move(destroy));
}

void DeviceCore::releaseLater(std::weak_ptr<const void> named, std::function<void()> destroy)
{
    // THE QUEUE IS THE EVIDENCE: armed (a known slot count) means it can date a park, and it needs no driver to
    // exist - an idle device still proves its own last submission (see DeviceClock). The act is handed over BY
    // COPY, because a queue that cannot park must not consume what the fallback below still has to run.
    if (retirement.parkingAvailable()) {
        const std::lock_guard<std::mutex> held(clock_mutex);
        if (parkRelease(named, destroy, clock)) {
            return;
        }
    }
    // NO EVIDENCE, SO NO PARKING: the honest answer to "we cannot prove it" is to stop the device (and count it),
    // never to guess a window that would destroy an object a submitted command buffer still names. The idle is a
    // host call on every queue, so it takes the queue's external-synchronization lock (see queue_submit): a frame
    // on another thread may be inside its submit right now (a release runs beside frames, R6). ANY BODY STILL
    // RECORDING IS WAITED OUT FIRST: a body holds a frame window from its first line, so "no window" already
    // means "no body" - the gate is how this device SAYS that, and a refusal can only mean this thread is inside
    // a body, which is the contradiction just ruled out.
    const vn::graphics::FrameGate::Exclusive bodies = body_gate.enterExclusive();
    (void)bodies;
    if (device != VK_NULL_HANDLE) {
        const std::lock_guard<std::mutex> submit_held(queue_submit);
        (void)device_table.vkDeviceWaitIdle(device);
    }
    {
        const std::lock_guard<std::mutex> held(clock_mutex);
        retirement.noteDeviceWait();
    }
    destroy();
}

bool DeviceCore::parkRelease(std::weak_ptr<const void> named, std::function<void()> destroy, const vn::graphics::DeviceClock& when)
{
    return retirement.retire(when, [this, named, destroy](const vn::graphics::DeviceClock* at) mutable {
        if (at != nullptr && named.use_count() > 1) {
            // STILL NAMED BY A VALUE THIS DEVICE LENT (a pass handle, a frame's read, an entry a frame resolved,
            // a host verb's share): another turn. The park keeps its own share, so the object cannot die before
            // the next turn.
            (void)this->parkRelease(named, destroy, *at);
            return;
        }
        destroy();
    });
}

bool DeviceCore::beginLabel(const VkCommandBuffer commands, const char8_t* const name, const float (&color)[4]) const noexcept
{
    if (debug_label_begin == nullptr || commands == VK_NULL_HANDLE || name == nullptr) {
        return false;
    }
    VkDebugUtilsLabelEXT label{};
    label.sType      = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    label.pLabelName = reinterpret_cast<const char*>(name);
    for (int index = 0; index < 4; ++index) {
        label.color[index] = color[index];
    }
    debug_label_begin(commands, &label);
    return true;
}

void DeviceCore::endLabel(const VkCommandBuffer commands) const noexcept
{
    if (debug_label_end != nullptr && commands != VK_NULL_HANDLE) {
        debug_label_end(commands);
    }
}

ContentTotals DeviceCore::contentNumbers() const noexcept
{
    const ContentCaches::Numbers numbers = caches.numbers();
    ContentTotals                totals;
    totals.stream_builds           = numbers.geometry.stream_builds;
    totals.stream_bytes            = numbers.geometry.stream_bytes;
    totals.program_builds          = numbers.programs.program_builds;
    totals.pipeline_builds         = numbers.programs.pipeline_builds;
    totals.texture_builds          = numbers.images.builds;
    totals.texture_bytes           = numbers.images.bytes;
    // THE LOCK'S OWN NUMBERS, read WITHOUT it (both are atomic): a frame's `locked` delta must not depend on the
    // sample taking the lock it measures.
    totals.cache_lock_acquisitions = caches.lockAcquisitions();
    totals.cache_lock_waits        = caches.lockWaits();
    return totals;
}

bool DeviceCore::resolveShadowSource(std::span<const vn::graphics::ImageSource>   inputs,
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
        const std::shared_ptr<TargetObjects> map_entry = target_table.lookup(&map);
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
            // binding it anyway would serve a picture the host declared it does not want, and the reference backend
            // refuses the same map for the same reason (`DepthFacts` / `depthPlan().sampleable`).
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
        out.has_view_projection = true;
        out.view_projection     = *view_projection;
        out.light               = light->id();
        record                  = map_entry;
        return true;
    }
    return false;
}

void DeviceCore::noteResidency(vn::graphics::ResidencyLedger& ledger) const
{
    const ContentCaches::Numbers     numbers          = caches.numbers();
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

bool DeviceCore::ensureOwnWindow(vn::String* why)
{
    if (own_window != nullptr) {
        return true; // one window per device: the call is idempotent
    }
    if (desc.presentation != vn::graphics::DevicePresentation::Probe) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: this device does not own a window (DevicePresentation::Handle names the host's)");
        }
        return false;
    }
    // THE WINDOW IS THE MODULE'S (`windowing-design.md` 2.6): the backend names a title and a client size, and the
    // platform half creates the native window. No toolkit, no platform type here.
    vn::windowing::WindowOptions options;
    options.title                             = vn::String(u8"Vine (vk)");
    options.width                             = kProbeWindowWidth;
    options.height                            = kProbeWindowHeight;
    options.visible                           = true;
    vn::windowing::WindowCreateResult created = vn::windowing::createWindow(options);
    if (created.window == nullptr) {
        if (why != nullptr) {
            *why = created.reason.empty() ? vn::String(u8"vk: the device-owned window could not be created") : std::move(created.reason);
        }
        return false;
    }
    own_window       = std::move(created.window);
    // THE CLOSE REQUEST IS RECORDED, NOT ACTED ON: the platform raises it inside `processEvents`, and the decision
    // (drop the window, detach the targets) belongs to the frame's start, after that dispatch returned.
    own_window_close = own_window->closeRequested.connect([this] { own_window_close_requested = true; });
    return true;
}

void DeviceCore::pumpOwnWindow()
{
    if (own_window == nullptr) {
        return;
    }
    // THE MODULE NEVER PUMPS BY ITSELF (window contract N5): the owner calls this, once per presenting frame, on the
    // thread that owns the window.
    own_window->processEvents(own_window);
    if (!own_window_close_requested) {
        return;
    }
    // THE OWNER DECIDES (N4): a close request on a window whose whole purpose is presenting ends the presentation.
    releaseOwnWindow();
    // AND THE SESSION SAYS SO: `capabilities().presentation` answers "can this device present a picture right now"
    // (see Capabilities). The window is gone and its target is detached, so the answer is false until a host asks
    // again (`createSurfaceTarget` brings up a new window and sets it back to true).
    presentation_wanted = false;
    caps.presentation   = false;
}

void DeviceCore::releaseOwnWindow() noexcept
{
    own_window_close.disconnect();
    own_window_close_requested = false;
    if (own_window == nullptr) {
        return;
    }
    // SURFACES FIRST, THE WINDOW LAST (`Window`'s own note): a `VkSurfaceKHR` still names the native window while the
    // window exists, so the targets detach before it goes. A target is left Detached - the next frame that names it
    // answers the window's own state instead of touching a dead surface.
    const vn::windowing::NativeWindowHandle own_handle = own_window->nativeHandle();
    for (const auto& surface : surfaces) {
        if (surface != nullptr && surface->nativeHandle() == own_handle) {
            surface->setWindowHandle({});
        }
    }
    own_window.reset();
}

VN_BACKEND_VK_NS_END
