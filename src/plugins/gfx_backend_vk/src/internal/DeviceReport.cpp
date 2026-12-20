#include <vine/backend_vk/internal/Device.hpp>

#include <cstddef>
#include <cstdint>

#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/FrameDriver.hpp>
#include <vine/graphics/FrameGate.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>

VN_BACKEND_VK_NS_BEGIN

using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticSeverity;

namespace
{

/**
 * @brief Builds a diagnostic message from a driver string.
 *
 * @param text The driver's `const char*`, or null.
 * @return The message, empty when @p text is null.
 */
vn::String messageOf(const char* text)
{
    return vn::String(reinterpret_cast<const char8_t*>(text != nullptr ? text : ""));
}

} // namespace

vn::graphics::FrameReport Device::frameReport() const noexcept
{
    // A report about THIS device's frames is its driver's books plus the device-level retention and residency numbers.
    return impl->session->frameReport();
}

Handles Device::handles() const noexcept
{
    Handles out;
    out.instance        = impl->instance;
    out.physical        = impl->physical;
    out.device          = impl->device;
    out.graphics        = impl->queue;
    out.graphics_family = impl->queue_family;
    out.validation      = impl->validation;
    return out;
}

std::uint64_t Device::contentPipelines() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate). Called from a frame body's thread it answers zero rather
    // than waiting for itself: no pipeline count is a better answer than a hung sink (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"contentPipelines()");
        return 0U;
    }
    return impl->caches.pipelinesCreated();
}

std::uint64_t Device::frameHeadStorageGrows() const noexcept
{
    return impl->session != nullptr ? impl->session->frameHeadStorageGrows() : 0U;
}

Device::RecordingNumbers Device::recordingNumbers() const noexcept
{
    if (impl->session == nullptr) {
        return RecordingNumbers{};
    }
    const FrameDriver::RecordingNumbers numbers = impl->session->recordingNumbers();
    RecordingNumbers out;
    out.barrier_dependencies = numbers.barrier_dependencies;
    out.barriers             = numbers.barriers;
    out.state_commands       = numbers.state_commands;
    out.debug_labels         = numbers.debug_labels;
    return out;
}

bool Device::debugMarkers() const noexcept
{
    return impl->debug_label_begin != nullptr;
}

Device::ContentCacheCounters Device::contentCacheCounters() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate). Called from a frame body's thread it answers an empty set
    // of counters rather than waiting for itself (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"contentCacheCounters()");
        return ContentCacheCounters{};
    }
    // TWO OWNERS, ONE ANSWER: the ring and the descriptor sets belong to the device's own driver (a second driver would
    // have its own), while the caches answer the rest. `Device` reports its own session's frame scratch, which is the
    // same answer a single-session tree has always given.
    const FrameDriver::ScratchNumbers scratch = impl->session->scratchNumbers();
    return ContentCacheCounters{ scratch.ring_builds,
                                 scratch.set_builds,
                                 scratch.sets_live,
                                 impl->caches.lockAcquisitions(),
                                 impl->caches.lockWaits() };
}

MemoryStats Device::memoryStats() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate). Called from a frame body's thread it answers empty stats
    // rather than waiting for itself (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"memoryStats()");
        return MemoryStats{};
    }
    return impl->allocator.stats();
}

TargetTable& Device::targetTable() noexcept
{
    return impl->target_table;
}

const TargetTable& Device::targetTable() const noexcept
{
    return impl->target_table;
}

ResidencyClaims& Device::residence() noexcept
{
    return impl->caches.residence();
}

const ResidencyClaims& Device::residence() const noexcept
{
    return impl->caches.residence();
}

Device::RetirementNumbers Device::retirementNumbers() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate). Called from a frame body's thread it answers zeros rather
    // than waiting for itself (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"retirementNumbers()");
        return RetirementNumbers{};
    }
    // AND THE QUEUE'S OWN LOCK: a release no longer waits for the frames (R6), so a park may be appending while this
    // verb reads the numbers.
    const DeviceCore::RetirementSnapshot numbers = impl->retirementNumbers();
    return RetirementNumbers{ numbers.pending, numbers.released, numbers.device_waits };
}

Device::PipelineCacheReport Device::pipelineCacheReport() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate). Called from a frame body's thread it answers an empty
    // report rather than waiting for itself (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"pipelineCacheReport()");
        return PipelineCacheReport{};
    }
    PipelineCacheReport report{
        .persisted       = impl->cache_books.persisted,
        .discarded       = impl->cache_books.discarded,
        .loaded_bytes    = impl->cache_books.loaded_bytes,
        .saved_bytes     = impl->cache_books.saved_bytes,
        .hits_measured   = impl->cache_books.hits_measured,
        .cache_hits      = impl->cache_books.cache_hits,
        .preload_handed  = impl->cache_books.preload_handed,
        .preload_refused = impl->cache_books.preload_refused,
    };
    // A HIT MOVES WHILE THE SESSION RUNS, so it is read from the recorder while there is one (the rest of the report is
    // fixed when it happens and kept in the books, which is what makes it readable after shutdown).
    if (impl->device != VK_NULL_HANDLE) {
        report.cache_hits = impl->caches.pipelineCacheHits();
    }
    return report;
}

void Device::reportDriverMessage(int severity_flags, const char* text)
{
    DiagnosticSeverity severity = DiagnosticSeverity::Info;
    if ((severity_flags & static_cast<int>(VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)) != 0) {
        severity = DiagnosticSeverity::Error;
    }
    else if ((severity_flags & static_cast<int>(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)) != 0) {
        severity = DiagnosticSeverity::Warning;
    }
    // M0 has no frame, so every driver message it can produce is about coming up - which is also why InitFailed is
    // the right category rather than a per-draw one (see the header).
    impl->report(deviceDiagnostic(severity, DiagnosticCategory::InitFailed, u8"vk.driver.message", messageOf(text)));
}

VN_BACKEND_VK_NS_END
