#include <vine/backend_vk/internal/Device.hpp>

#include <cstdint>

#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/FrameDriver.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/graphics/FrameReport.hpp>

VN_BACKEND_VK_NS_BEGIN

vn::graphics::FrameReport Device::frameReport() const noexcept
{
    // A REPORT ABOUT THIS DEVICE'S FRAMES IS DELIBERATELY READ BESIDE FRAMES (see `FrameDriver::answered_books`): the
    // driver publishes one CLOSED frame value under its books lock, and the retention / residency / memory facts come
    // from the allocator, the content lock and the timeline's own locks - so a host polling the report while another
    // driver records neither races nor waits for that frame. This is the ONE diagnostic reader that does not take the
    // host-verb gate; the pinned case `VkMultiSessionTest.AFrameEndBesideARecordingDriverKeepsTheContentThatDriverNames`
    // observes residency while a frame body is still inside the frame.
    return impl->session->frameReport();
}

Handles Device::handles() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb): the handle fields are rewritten by initialize() /
    // shutdown() under the exclusive gate, so copying them beside a frame would read a half-released session. From a
    // frame body's thread it answers an empty value (all handles null, family 0).
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"handles()");
    if (!device_lock) {
        return {};
    }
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
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb). Called from a frame body's thread it answers zero
    // rather than waiting for itself: no pipeline count is a better answer than a hung sink.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"contentPipelines()");
    if (!device_lock) {
        return 0U;
    }
    return impl->caches.pipelinesCreated();
}

std::uint64_t Device::frameHeadStorageGrows() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb): the number is a frame thread's counter, so it is
    // read between frames - from inside a frame body it answers 0 instead of waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"frameHeadStorageGrows()");
    if (!device_lock) {
        return 0U;
    }
    return impl->session != nullptr ? impl->session->frameHeadStorageGrows() : 0U;
}

RecordingNumbers Device::recordingNumbers() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb): the recording counters are written by the frame
    // thread, so a reader between frames takes the gate; from inside a frame body it answers zeros.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"recordingNumbers()");
    if (!device_lock) {
        return RecordingNumbers{};
    }
    if (impl->session == nullptr) {
        return RecordingNumbers{};
    }
    return impl->session->recordingNumbers();
}

bool Device::debugMarkers() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb): the extension entry points are cleared by
    // shutdown(), so a reader from a frame body's thread is refused and answers false rather than racing teardown.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"debugMarkers()");
    if (!device_lock) {
        return false;
    }
    return impl->debug_label_begin != nullptr;
}

ContentCacheCounters Device::contentCacheCounters() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb). Called from a frame body's thread it answers an empty
    // set of counters rather than waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"contentCacheCounters()");
    if (!device_lock) {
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
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb). Called from a frame body's thread it answers empty
    // stats rather than waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"memoryStats()");
    if (!device_lock) {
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

ResidencyClaims& Device::residency() noexcept
{
    return impl->caches.residency();
}

const ResidencyClaims& Device::residency() const noexcept
{
    return impl->caches.residency();
}

RetirementNumbers Device::retirementNumbers() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb). Called from a frame body's thread it answers zeros
    // rather than waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"retirementNumbers()");
    if (!device_lock) {
        return RetirementNumbers{};
    }
    // AND THE QUEUE'S OWN LOCK: a release no longer waits for the frames (R6), so a park may be appending while this
    // verb reads the numbers.
    return impl->retirementNumbers();
}

PipelineCacheReport Device::pipelineCacheReport() const noexcept
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb). Called from a frame body's thread it answers an empty
    // report rather than waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"pipelineCacheReport()");
    if (!device_lock) {
        return PipelineCacheReport{};
    }
    PipelineCacheReport report = impl->cache_books;
    // A HIT MOVES WHILE THE SESSION RUNS, so it is read from the recorder while there is one (the rest of the report is
    // fixed when it happens and kept in the books, which is what makes it readable after shutdown).
    if (impl->device != VK_NULL_HANDLE) {
        report.cache_hits = impl->caches.pipelineCacheHits();
    }
    return report;
}

VN_BACKEND_VK_NS_END
