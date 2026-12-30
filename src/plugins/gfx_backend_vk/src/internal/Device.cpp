#include <vine/backend_vk/internal/Device.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>

// volk is built with VOLK_NO_DEVICE_PROTOTYPES (see third_party/volk/CMakeLists.txt): device-level commands are not
// declared as free functions, and `VolkDeviceTable` is the supported way to reach them - one table filled per device.
#include <volk.h>

#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/FrameDriver.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/MaterialDescription.hpp>
#include <vine/graphics/PrepareReport.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/windowing/Window.hpp>

VN_BACKEND_VK_NS_BEGIN

using vn::graphics::Capabilities;
using vn::graphics::DeviceDesc;
using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticSeverity;
using vn::graphics::FrameDescription;
using vn::graphics::PresentOutcome;
using vn::graphics::PresentTarget;
using vn::graphics::RenderTarget;
using vn::graphics::SurfaceTargetResult;
using vn::graphics::SurfaceTargetStatus;

Device::Device(const DeviceDesc& desc)
  : impl(std::make_unique<DeviceCore>())
{
    // THE DRIVER IS CREATED BY `DeviceCore` WITH THE DEVICE, not with the Vulkan session: it holds the bookkeeping a
    // report reads before `initialize()` and after `shutdown()`, and `create()` is what gives it objects.
    impl->desc = desc;
    // THE CREATION INTENT IS ANSWERED BEFORE ANY SESSION EXISTS (see DeviceWindows::presenting): a host reads
    // `capabilities().presentation` before it drives a frame; a session that turns out to serve nothing (no surface
    // extension, a window that would not come up) says so when initialize() answers.
    impl->windows.setMode(desc.presentation);
    // THE HOST'S DIAGNOSTIC SINK: how many drivers' frames report to one host sink is the host's contract, so the
    // core hands every report to this lambda - and `DeviceCore::report` serialises the calls.
    impl->setReportSink([this](const vn::graphics::RenderDiagnostic& diagnostic) { reportDiagnostic(diagnostic); });
    // THE HOST'S DIRECTORY, converted ONCE: vn::String carries UTF-8 bytes, and std::filesystem::path is what the file
    // work speaks, so the two meet here instead of at every use.
    if (!desc.cache_directory.empty()) {
        const std::u8string text = std::u8string(desc.cache_directory.c_str());
        impl->cache_directory    = std::filesystem::path(text);
    }
}

Device::~Device()
{
    shutdown();
}

bool Device::initialize()
{
    if (impl->device_lost) {
        // A LOST SESSION CANNOT BE REUSED: the rebuild a host is asking for starts by letting the dead one go.
        // Vulkan allows a lost device's objects to be destroyed, which is what shutdown() does (and why the process
        // does not have to leak them to recover).
        shutdown();
        if (impl->device != VK_NULL_HANDLE) {
            // TEARDOWN WAS REFUSED (the idle wait failed for a reason other than the loss, see DeviceCore::close): the
            // lost session is still alive, so initialization did not happen. Answering true here would contradict
            // initialized() and leave the host driving a dead device.
            return false;
        }
    }
    if (impl->device != VK_NULL_HANDLE) {
        // A session that is already up is the "re-announced, unchanged" case: nothing is torn down, nothing rebuilt.
        return true;
    }
    if (!impl->open()) {
        // THE ONE FAILURE EXIT: the session releases whatever it built (see DeviceCore::open / close).
        shutdown();
        return false;
    }
    return true;
}

void Device::shutdown()
{
    impl->close();
}

bool Device::initialized() const noexcept
{
    // ONE RULE (see DeviceCore::deviceUp): a lost device is not up even though its handle is still there - that is
    // the answer a host rebuilds on (see noteDeviceLost). The handle survives until shutdown()/initialize() so the
    // objects can be destroyed in order.
    return impl->deviceUp();
}

void Device::refuseNextSubmit() noexcept
{
    impl->refuse_submit.store(true, std::memory_order_relaxed);
}

void Device::refuseNextCompletionFence() noexcept
{
    impl->refuse_fence.store(true, std::memory_order_relaxed);
}

void Device::refuseNextInitializeAfterInstance() noexcept
{
    impl->refuse_initialize_after_instance = true;
}

void Device::limitSamplerCountForTest(const std::uint32_t max_samplers) noexcept
{
    // A NUMBER, NOT A VULKAN OBJECT, under the cache's own lock (see the header): a test sets it between frames and the
    // next sampler state resolved by the frame head is refused past it. Called from a frame body the verb is refused
    // like every other host verb instead of racing the frame head that holds the cache lock.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"limitSamplerCountForTest()");
    if (!device_lock) {
        return;
    }
    impl->caches.overrideMaxSamplerCountForTest(max_samplers);
}

void Device::setMemoryBlockCreator(MemoryBlockCreator creator)
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb): it waits for the frames in flight instead of racing
    // them; called from a frame body's thread it does nothing instead of waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"setMemoryBlockCreator()");
    if (!device_lock) {
        return;
    }
    // A TEST SEAM, NOT A POLICY (see the header): blocks are created lazily, so this is read by the first target or
    // texture that needs one, and empty means the device table's own `vkAllocateMemory`.
    impl->allocator.setBlockCreator(std::move(creator));
}

void Device::setDefaultContentProgram(vn::sptr<const vn::graphics::ShaderProgram> program)
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb): it waits for the frames in flight instead of racing
    // them; called from a frame body's thread it does nothing instead of waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"setDefaultContentProgram()");
    if (!device_lock) {
        return;
    }
    // THE DRIVER'S SETTING (see RenderFrameExecutor::setDefaultContentProgram): this device runs its own frames through
    // its own session, so a caller that drives the device directly keeps the shape it had - and a real second driver
    // would be told its own program, not this one's.
    impl->session->setDefaultContentProgram(std::move(program));
}

vn::graphics::RenderFrameExecutor* Device::createFrameDriver()
{
    if (impl->device_lost) {
        return nullptr;
    }
    // A DRIVER BORROWED BEFORE initialize() IS BUILT BY IT (R1: an engine attaches first); one borrowed from a device
    // that is ALREADY up must come up here, or it would answer frames with no command pool. A HOST VERB, so it owns
    // the gate; from a frame body's thread it answers null (creating drivers from a sink is wiring this layer cannot
    // serve).
    const FrameGate::Exclusive guard = impl->enterHostVerb(u8"createFrameDriver()");
    if (!guard) {
        return nullptr;
    }
    std::unique_ptr<FrameDriver> session = std::make_unique<FrameDriver>(*impl);
    if (impl->device != VK_NULL_HANDLE) {
        if (session->create() != FrameDriver::CreateRefusal::Ok) {
            session->destroy();
            impl->report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.command_machinery_failed",
                                          u8"vk: a borrowed frame driver could not create its command pool / fence"));
            return nullptr;
        }
        if (!session->createScratch()) {
            session->destroy();
            impl->report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.content_pool_failed",
                                          u8"vk: a borrowed frame driver's uniform ring / descriptor pool could not be created"));
            return nullptr;
        }
    }
    impl->extra_sessions.push_back(std::move(session));
    return impl->extra_sessions.back().get();
}

void Device::releaseFrameDriver(vn::graphics::RenderFrameExecutor& session)
{
    if (&session == impl->session.get()) {
        return; // the device's own driver is not a host's to return (see the header)
    }
    const FrameGate::Exclusive guard = impl->enterHostVerb(u8"releaseFrameDriver()");
    if (!guard) {
        // From a frame body's thread the answer is "nothing was released": destroying a driver a frame is running on
        // would be a use-after-free, and the refusal was reported by enterHostVerb.
        return;
    }
    const auto found = std::find_if(impl->extra_sessions.begin(), impl->extra_sessions.end(), [&session](const std::unique_ptr<FrameDriver>& candidate) {
        return candidate.get() == &session;
    });
    if (found == impl->extra_sessions.end()) {
        return; // not one this device handed out
    }
    // THE CALLER GUARANTEES NOTHING IS DRIVING IT (see the header): the body lock above is what makes that
    // guarantee cheap to honour - no frame body can be in flight while these objects go. The device is still stopped
    // first: a driver may own a retired fence whose wait failed, and destroying it while work may still reference it
    // would be invalid. A refused idle keeps the driver registered so the host can retry.
    if (impl->device != VK_NULL_HANDLE) {
        if (const std::optional<WaitIdleProof> proof = impl->waitIdleProof(); proof.has_value()) {
            const auto idle = impl->queueService().waitIdle(*proof);
            if (idle.result != VK_SUCCESS && idle.result != VK_ERROR_DEVICE_LOST) {
                impl->report(deviceDiagnostic(DiagnosticSeverity::Error,
                                              DiagnosticCategory::SubmissionFailed,
                                              u8"vk.session.device_wait_failed",
                                              vn::String(u8"vk: vkDeviceWaitIdle failed before a frame driver was released; the driver was kept")));
                return;
            }
        }
        (*found)->destroy();
    }
    impl->extra_sessions.erase(found);
}

vn::graphics::RenderFrameExecutor& Device::executor()
{
    // THE DEVICE'S OWN DRIVER (see FrameDriver): the frames a host drives through the device are this object's
    // frames, and `createFrameDriver()` hands out the others.
    return *impl->session;
}

void Device::setRenderTarget(RenderTarget* target)
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb): it waits for the frames in flight instead of racing
    // them; called from a frame body's thread it does nothing instead of waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"setRenderTarget()");
    if (!device_lock) {
        return;
    }
    // THIS VERB BUILDS WHAT IT ANNOUNCES (see RenderDevice::setRenderTarget): "a target can be built without a frame",
    // so a later frame that names this target finds its attachments built and builds nothing. The table reports its own
    // refusal once and answers no record; the announcement is then not taken (the host learns at the call site, not on
    // the first frame).
    if (target != nullptr) {
        (void)impl->target_table.ensure(*target);
    }
}

void Device::releaseRenderTarget(RenderTarget* target)
{
    // NO BODY GATE (R6, S6c-2b): this verb does not wait for the frames in flight, it removes the entry and PARKS the
    // images. A frame that had already resolved this target keeps a pointer into the entry, and the park keeps the
    // object alive until the watermark has passed that frame - so the release is safe without stopping anything.
    // THE PARK IS THE TABLE'S OWN SEAM (see TargetTable::open): "the entry leaves the map" and "the images wait for
    // the watermark" are one call, so no caller can do half of it.
    if (target == nullptr) {
        return;
    }
    (void)impl->target_table.release(target);
}

vn::graphics::SurfaceTargetResult Device::createSurfaceTarget(const vn::windowing::NativeWindowHandle native_handle)
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::enterHostVerb): it appends to the device's window list, which every
    // frame body reads - so it waits for the frames in flight. Called from a frame body's thread it answers
    // UnsupportedSurface rather than waiting for itself.
    const FrameGate::Exclusive device_lock = impl->enterHostVerb(u8"createSurfaceTarget()");
    if (!device_lock) {
        return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
    }

    // A DISPLAY-LESS DEVICE ANSWERS SILENTLY: that is a first-class state, not a failure (see SurfaceTargetStatus).
    // THE WINDOW POLICY IS DeviceWindows' (see DeviceWindows::createTarget): this verb keeps the host-verb gate and
    // states whether the live session exists so a target created after initialize() attaches at once.
    return impl->windows.createTarget(native_handle, initialized());
}

Capabilities Device::capabilities() const noexcept
{
    // THE PRESENTATION ANSWER HAS ONE SOURCE (see DeviceWindows::presenting): a session that cannot present or whose
    // window closed answers false here without a duplicated flag. THE REST IS THE PUBLISHED SNAPSHOT (see
    // DeviceCore::capabilities): one whole value, readable from any thread (N6) while bring-up or teardown moves it.
    Capabilities out = impl->capabilities();
    out.presentation = impl->windows.presenting();
    return out;
}

PresentOutcome Device::executeFrame(const FrameDescription& frame, PresentTarget* present_to)
{
    // THE FRAME IS THE DRIVER'S (see FrameDriver): this verb exists because a device is also a RenderFrameExecutor
    // (RenderBackend is the aggregate), so it answers the driver `executor()` hands out.
    return impl->session->executeFrame(frame, present_to);
}

bool Device::releaseContent(const vn::graphics::Material& material)
{
    (void)material;
    // MATERIALS KEEP NO PER-MATERIAL GPU STATE: their values are packed into each draw's uniform buffer. The
    // object is content, so a live device accepts the release; a shut-down device has nothing to answer for.
    return initialized();
}

bool Device::releaseContent(const vn::graphics::MaterialInstance& instance)
{
    (void)instance;
    return initialized();
}

bool Device::releaseContent(vn::rptr<const vn::Object> content)
{
    // NO BODY GATE (R6, S6c-2b): a release does not wait for the frames in flight. What makes it safe is the cache
    // lock (a frame head resolves under it, so the tables are never read mid-erase) plus the park (a frame that
    // already resolved these objects keeps them alive until the watermark). It waits at most for ONE cache
    // operation, never for a whole frame.
    if (content == nullptr || !initialized()) {
        return false;
    }

    // ONE TYPE DISPATCH: the SDK names the entry with Object because the four content types have no common narrower
    // base (see graphics-content-lifecycle.md). No two of them are related, and a Texture2D / CubeMap answers through
    // Texture.
    if (const auto* geometry = vn::obj_cast<const vn::graphics::Geometry>(content)) {
        // THE CACHED VALUE, NEVER A BUILD (`F5`): the entry a release can name is the one this object already left, and
        // `description()` would BUILD the shape the object moved on to - an allocation, a value nobody asked to keep, and
        // a cache slot replaced under the reader's feet. A revision nobody has described has nothing resident, so null is
        // the truthful answer here; a SUPERSEDED revision stays until the value that keys it ends, which is the frame-end
        // sweep's (see sweepUnheldGeometries).
        const vn::sptr<const vn::graphics::GeometryDescription> description = geometry->cachedDescription();
        const std::size_t                                       dropped     = description != nullptr ? impl->caches.releaseGeometry(description) : 0U;
        if (dropped > 0U) {
            ++impl->released_nodes;
        }
        return true;
    }
    if (const auto* program = vn::obj_cast<const vn::graphics::ShaderProgram>(content)) {
        // THE SAME READ (`F5`): the compiled halves of the revision nobody can name any more end at the frame end that
        // finds the text ended, not here.
        const vn::sptr<const vn::graphics::ShaderProgramDescription> description = program->cachedDescription();
        const std::size_t                                            dropped     = description != nullptr ? impl->caches.releaseProgram(description) : 0U;
        if (dropped > 0U) {
            ++impl->released_nodes;
        }
        return true;
    }
    if (const auto* texture = vn::obj_cast<const vn::graphics::Texture>(content)) {
        if (impl->caches.releaseTexture(*texture) > 0U) {
            ++impl->released_nodes;
        }
        return true;
    }
    return false;
}

bool Device::releaseStreams(const void* const buffer)
{
    // NO BODY GATE (R6, S6c-2b): a release does not wait for the frames in flight. What makes it safe is the cache
    // lock (a frame head resolves under it, so the tables are never read mid-erase) plus the park (a frame that
    // already resolved these objects keeps them alive until the watermark). It waits at most for ONE cache
    // operation, never for a whole frame.
    if (!initialized()) {
        return false;
    }
    const std::size_t dropped = impl->caches.releaseStreams(buffer);
    if (dropped > 0U) {
        ++impl->released_nodes;
    }
    return true;
}

bool Device::releaseContent(const vn::Buffer<float>& buffer)
{
    return releaseStreams(&buffer);
}

bool Device::releaseContent(const vn::Buffer<std::uint32_t>& buffer)
{
    return releaseStreams(&buffer);
}

vn::graphics::PrepareReport Device::prepareFrame(const FrameDescription& frame, PresentTarget* present_to)
{
    // The same forward the frame takes: a warm-up submits a transfer batch of its own, so it is a driver verb too.
    return impl->session->prepareFrame(frame, present_to);
}

VN_BACKEND_VK_NS_END
