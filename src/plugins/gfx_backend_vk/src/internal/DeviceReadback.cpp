#include <vine/backend_vk/internal/Device.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/backend_vk/internal/ImageLayout.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ReadbackStaging.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/graphics/Readback.hpp>
#include <vine/graphics/RenderTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

using vn::graphics::colorBytesPerTexel;
using vn::graphics::decodeDepth;
using vn::graphics::depthBytesPerTexel;
using vn::graphics::ReadbackStatus;

std::optional<std::span<const std::byte>>
Device::copyImageToHost(ReadbackStaging& staging, VkImage image, VkImageAspectFlags aspect, const ImageLayout current, const VkExtent3D extent)
{
    // RECORD: the image's OWN layout -> transfer source -> copy -> THE SAME LAYOUT AGAIN. A readback is a device verb,
    // not a pass: it reads ONE image and leaves it exactly where it found it, so no record changes and no other
    // attachment of the set moves. The starting layout is never `Undefined` - the caller refused a target no pass has
    // drawn into before it got here.
    recordBarrier(impl->device_table, staging.commands(), barrierBetween(image, stateOf(current), transferReadState(), aspect));
    staging.recordCopy(image, aspect, extent, transferReadState().layout);
    recordBarrier(impl->device_table, staging.commands(), barrierBetween(image, transferReadState(), stateOf(current), aspect));

    const StagingRunResult run = impl->runStaging(staging);
    if (!run.ran()) {
        // The mechanism hands back the VkResults so the session-level fact is classified where every other queue call
        // is (see noteDeviceLost); the read itself answers Failed like any other failed transfer.
        (void)impl->noteDeviceLost(run.submit, "vkQueueSubmit");
        (void)impl->noteDeviceLost(run.wait, "vkWaitForFences");
        return std::nullopt;
    }
    return staging.bytes();
}

namespace
{

/**
 * @brief WHAT ONE READBACK COPIES once the device is stopped: the image, the aspect its barriers name, the layout it is
 *        put back into, the whole extent copied and the texel width the staging size was computed from.
 */
struct ReadbackSource {
    VkImage            image{ VK_NULL_HANDLE };
    VkImageAspectFlags aspect{ 0 };
    ImageLayout        layout{ ImageLayout::Undefined };
    VkExtent3D         extent{};
    std::uint32_t      texel_width{ 0 };
};

/**
 * @brief ONE READBACK'S RITUAL, shared by the colour and the depth verb: the guards, the snapshot check, the counted
 *        device stop, the re-check under the gate, the staging copy and the decode.
 *
 * @details
 * - ONE SEQUENCE, TWO VERBS (`G5` / `G6`): the two verbs differ only in WHICH image they copy and WHAT its bytes mean.
 *   What they share - refusing a call from inside a frame (`Failed`, not hung), refusing before the device stops when a
 *   snapshot can answer, the counted stop under the exclusive gate, the second look at the record a frame may have
 *   rebuilt while the verb waited, the staging open and the copy - used to be written twice, so a protocol change had
 *   to be made in both bodies.
 * - THE TWO HALVES OF THE REFUSAL ANSWER ARE THE VERB'S OWN, as two callables: @p peek_check answers from the
 *   `TargetTable::Peek` snapshot BEFORE the wait (a refusal a snapshot can give costs no device stop), and
 *   @p record_pick answers from the record looked up AGAIN under the gate and fills @p ReadbackSource. Both answer
 *   `ReadbackStatus::Ok` for "no refusal"; any other value is returned as the refusal.
 * - THE ANSWER IS BUILT ONLY ONCE THERE IS A PICTURE: @p decode turns the staged bytes into the value or answers
 *   nothing (a short decode is a failure), and a refusal always carries an empty picture (the SDK's rule).
 *
 * @param core        The device core the gate, the record and the staging unit are reached through.
 * @param image       The image the verb was asked to read (borrowed; its target is checked here).
 * @param kind        The `ImageRef` kind this verb serves (the other kind is `Invalid`).
 * @param peek_check  (const TargetTable::Peek&) -> ReadbackStatus: the refusals a snapshot can give before the wait.
 * @param record_pick (TargetObjects&, ReadbackSource&) -> ReadbackStatus: the refusals under the gate and the copy's
 *                    facts.
 * @param decode      (std::span<const std::byte>, const ReadbackSource&) -> std::optional<std::vector<T>>: the picture,
 *                    or nothing when the bytes are not a whole picture.
 * @param copy        (ReadbackStaging&, const ReadbackSource&) -> std::optional<std::span<const std::byte>>: records
 *                    and runs the copy (`Device::copyImageToHost`).
 * @return `Ok` and the decoded value, or the first refusal with an empty value.
 */
template <typename T, typename PeekCheck, typename RecordPick, typename Decode, typename Copy>
vn::graphics::ReadbackResult<T> readImage(DeviceCore&                        core,
                                          const vn::graphics::ImageRef&      image,
                                          const vn::graphics::ImageRef::Kind kind,
                                          PeekCheck&&                        peek_check,
                                          RecordPick&&                       record_pick,
                                          Decode&&                           decode,
                                          Copy&&                             copy)
{
    // ONE ANSWER: a refusal is a status with NO picture, so a refused read cannot hand out bytes it never wrote.
    const auto fail = [](const ReadbackStatus reason) { return vn::graphics::ReadbackResult<T>{ reason, {} }; };

    if (image.kind() != kind) {
        return fail(ReadbackStatus::Invalid); // the wrong verb for this image
    }
    const vn::graphics::RenderTarget* target = image.target();

    // A READBACK ASKED FROM INSIDE A FRAME WOULD WAIT FOR THAT SAME FRAME (see DeviceCore::body_gate): it is refused,
    // not hung. `Failed` says the verb did not run; a hook or a sink calling back into the device is a host protocol
    // violation, not a device fact worth a report on the frame's diagnostic channel.
    if (core.body_gate.heldByThisThread()) {
        return fail(ReadbackStatus::Failed);
    }
    if (!(core.device != VK_NULL_HANDLE && !core.device_lost)) {
        return fail(ReadbackStatus::Failed);
    }
    if (target == nullptr) {
        return fail(ReadbackStatus::Invalid);
    }

    // THE ANSWERS A SNAPSHOT CAN GIVE COME BEFORE THE WAIT (see TargetTable::peek): a target this device never built,
    // an attachment that does not exist, a picture no pass has drawn, a format the readback contract does not serve -
    // and the device's own ability to copy to the host at all. A frame may rebuild the target while this verb waits
    // below, so every answer is checked AGAIN under the gate; this pass only spares the device the stop, which is the
    // rule a refusal owes a caller.
    if (const ReadbackStatus status = peek_check(core.target_table.peek(target)); status != ReadbackStatus::Ok) {
        return fail(status);
    }

    // THE WAIT THE DEVICE NAMES FOR THE HOST, AND IT IS COUNTED (see DeviceCore::body_gate): with several drivers,
    // "between frames" is not a moment the host can see, so the gate says "no frame body runs while this verb runs" -
    // it waits for the frames in flight, not for a session. THE COMMAND MACHINERY IS THE READBACK'S OWN (see
    // ReadbackStaging): nothing here borrows a driver's command pool, fence or ring.
    const FrameGate::Exclusive device_lock = core.body_gate.enterExclusive();
    if (!device_lock) {
        return fail(ReadbackStatus::Failed); // the guard above covers this thread; a refused gate is still a refusal
    }
    // ONE COUNTED DEVICE STOP per readback (F7): this is the counter the host reads, and the same counter the device's
    // other destructive idles raise (G6). A refusal answered above never reaches this line.
    core.noteDeviceWait();
    if (!(core.device != VK_NULL_HANDLE && !core.device_lost)) {
        return fail(ReadbackStatus::Failed); // the device went down while this verb waited for the gate
    }

    // THE AUTHORITATIVE LOOK: the frames that ran while this verb waited may have rebuilt or replaced the target.
    const std::shared_ptr<TargetObjects> entry = core.target_table.lookup(target);
    if (entry == nullptr || !entry->built()) {
        return fail(ReadbackStatus::NotReady);
    }
    ReadbackSource source{};
    if (const ReadbackStatus status = record_pick(*entry, source); status != ReadbackStatus::Ok) {
        return fail(status);
    }

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(source.extent.width) * static_cast<VkDeviceSize>(source.extent.height) *
                               static_cast<VkDeviceSize>(source.texel_width);

    // THE COPY MECHANISM IS ReadbackStaging's (its own command pool and fence, the staging buffer, submit, wait,
    // mapping); the verb says WHAT to copy and what the bytes mean.
    ReadbackStaging      staging;
    const StagingRefusal opened = staging.open(core.device_table, core.device, core.allocator, core.queue_family, bytes);
    if (opened == StagingRefusal::Unsupported) {
        return fail(ReadbackStatus::Unsupported); // no host-visible coherent memory: this device cannot copy to the host
    }
    if (opened != StagingRefusal::Ok) {
        return fail(ReadbackStatus::Failed);
    }

    const std::optional<std::span<const std::byte>> copied = copy(staging, source);
    if (!copied.has_value() || copied->size() != static_cast<std::size_t>(bytes)) {
        return fail(ReadbackStatus::Failed); // a copy that is not a whole picture is not a picture of anything
    }
    std::optional<std::vector<T>> values = decode(*copied, source);
    if (!values.has_value()) {
        return fail(ReadbackStatus::Failed);
    }
    // THE ANSWER OWNS THE PICTURE, and it is built only once there IS one: a refusal hands back an empty vector, so a
    // caller cannot read bytes this call never wrote (the SDK's rule, see ReadbackResult).
    return vn::graphics::ReadbackResult<T>{ ReadbackStatus::Ok, std::move(*values) };
}

} // namespace

vn::graphics::ColorReadback Device::readColorImage(const vn::graphics::ImageRef& image)
{
    // THE TWO REFUSAL PHASES OF A COLOUR READBACK, before and after the device stop (see readImage):
    // - a target this device never built, an attachment that does not exist, a picture no pass has drawn, a format the
    //   readback contract does not serve - and the device's own ability to copy to the host at all, which is a
    //   property of its memory types rather than of this target;
    // - the same answers again from the record the authoritative lookup returned, because a frame may rebuild the
    //   target while this verb waits.
    // ONE TABLE SAYS WHAT A COLOUR READBACK IS, and it is the SDK's - the same one a host indexes the answer with, so
    // the copy and the reader cannot disagree about a texel's width. An 8-bit attachment is one byte per channel (1, 2
    // or 4), so a mask reads back like a picture does; a float format has no packing there and is refused before the
    // device stops.
    const auto peek_check = [&](const TargetTable::Peek& peek) -> ReadbackStatus {
        const int attachment = image.attachment();
        if (!peek.built) {
            return ReadbackStatus::NotReady;
        }
        if (attachment < 0 || static_cast<std::size_t>(attachment) >= peek.shape.color_formats.size()) {
            return ReadbackStatus::Invalid;
        }
        if (peek.fresh) {
            // BUILT IS NOT DRAWN: the images exist now that `setRenderTarget` builds the announce, but their
            // contents are UNDEFINED until a pass writes them, and "undefined" is not a picture. Asked after the
            // range check, so an index the target does not have is Invalid whether or not anything drew.
            return ReadbackStatus::NotReady;
        }
        if (!colorBytesPerTexel(peek.shape.color_formats[static_cast<std::size_t>(attachment)]).has_value()) {
            return ReadbackStatus::Unsupported;
        }
        if (!impl->allocator.supportsHostVisible()) {
            return ReadbackStatus::Unsupported; // no host-visible coherent type: this device cannot copy to the host
        }
        return ReadbackStatus::Ok;
    };
    const auto record_pick = [&](TargetObjects& images, ReadbackSource& source) -> ReadbackStatus {
        const int attachment = image.attachment();
        if (attachment < 0 || static_cast<std::size_t>(attachment) >= images.colorCount()) {
            return ReadbackStatus::Invalid;
        }
        if (images.fresh.load(std::memory_order_relaxed)) {
            return ReadbackStatus::NotReady; // built but never drawn (see the pre-gate check's note)
        }
        const std::size_t                  attachment_index = static_cast<std::size_t>(attachment);
        const std::optional<std::uint32_t> texel_width      = colorBytesPerTexel(images.desc.shape.color_formats[attachment_index]);
        if (!texel_width.has_value()) {
            return ReadbackStatus::Unsupported;
        }
        source.image       = images.colors[attachment_index];
        source.aspect      = VK_IMAGE_ASPECT_COLOR_BIT;
        source.layout      = images.color_layouts[attachment_index];
        source.extent      = VkExtent3D{ static_cast<std::uint32_t>(images.width()), static_cast<std::uint32_t>(images.height()), 1U };
        source.texel_width = *texel_width;
        return ReadbackStatus::Ok;
    };
    const auto decode = [](const std::span<const std::byte> bytes, const ReadbackSource&) -> std::optional<std::vector<std::uint8_t>> {
        // THE PICTURE IS THE STAGED BYTES OF ONE WHOLE IMAGE, already checked to be `bytes` long (see readImage).
        std::vector<std::uint8_t> pixels(bytes.size());
        std::memcpy(pixels.data(), bytes.data(), bytes.size());
        return pixels;
    };
    const auto copy = [this](ReadbackStaging& staging, const ReadbackSource& source) {
        // Where each picture is stays this backend's knowledge (the per-image `color_layouts` records), which
        // `copyImageToHost` reads.
        return copyImageToHost(staging, source.image, source.aspect, source.layout, source.extent);
    };
    return readImage<std::uint8_t>(*impl, image, vn::graphics::ImageRef::Kind::Color, peek_check, record_pick, decode, copy);
}

vn::graphics::DepthReadback Device::readDepthImage(const vn::graphics::ImageRef& image)
{
    // THE DEPTH FORMAT IS THE ONE THE ATTACHMENTS WERE BUILT WITH, never `RenderTarget::depthFormat()` (that is the
    // host's current declaration, which may have changed since the build while the image did not): the same value
    // decides the texel width, the aspect mask and the decode, so the three cannot disagree. It is picked with the
    // record under the gate and handed to the decode.
    std::optional<vn::graphics::RenderTarget::DepthFormat> format;

    // THE TWO REFUSAL PHASES OF A DEPTH READBACK, before and after the device stop (see readImage):
    // - A BORROWED DEPTH NAMES NOTHING ON THIS TARGET - the image belongs to the lender (RenderTarget::shareDepth) - so
    //   the caller's fix is to read the SOURCE target, and the answer is `Invalid` rather than "this device cannot
    //   read depth"; D24 is Vulkan's COMBINED depth/stencil format with no plain depth copy, so it is refused rather
    //   than decoded into numbers that look like depths and are not;
    // - a MULTISAMPLED DEPTH DECLARED UNREAD has no single-sample picture to copy (RenderTarget::setDepthPromotion):
    //   the only image is the sample buffer, which no copy may name - permanent for this declaration, so `Unsupported`
    //   rather than `NotReady`;
    // - the same answers again from the record the authoritative lookup returned, because a frame may rebuild the
    //   target while this verb waits.
    const auto peek_check = [&](const TargetTable::Peek& peek) -> ReadbackStatus {
        if (!peek.built) {
            return ReadbackStatus::NotReady;
        }
        if (peek.borrowed_depth) {
            return ReadbackStatus::Invalid; // the built record's depth belongs to its lender
        }
        if (!peek.shape.depth_format.has_value()) {
            return ReadbackStatus::Invalid;
        }
        if (peek.shape.samples > 1U && !peek.sampled_depth) {
            return ReadbackStatus::Unsupported;
        }
        if (peek.fresh) {
            return ReadbackStatus::NotReady; // built but never drawn: the depth is UNDEFINED
        }
        if (!depthBytesPerTexel(*peek.shape.depth_format).has_value()) {
            return ReadbackStatus::Unsupported;
        }
        if (!impl->allocator.supportsHostVisible()) {
            return ReadbackStatus::Unsupported; // no host-visible coherent type: this device cannot copy to the host
        }
        return ReadbackStatus::Ok;
    };
    const auto record_pick = [&](TargetObjects& images, ReadbackSource& source) -> ReadbackStatus {
        if (images.borrowsDepth()) {
            return ReadbackStatus::Invalid; // the BUILT record borrows its depth, whatever the host declares now
        }
        const std::optional<vn::graphics::RenderTarget::DepthFormat> picked = images.desc.shape.depth_format;
        if (!picked.has_value()) {
            return ReadbackStatus::Invalid; // no depth attachment at all: the request names nothing
        }
        if (!images.hasDepthPicture()) {
            return ReadbackStatus::Unsupported; // a multisampled depth declared unread: nothing was resolved into a picture
        }
        if (images.fresh.load(std::memory_order_relaxed)) {
            return ReadbackStatus::NotReady; // built but never drawn (see the pre-gate check's note)
        }
        const std::optional<std::uint32_t> texel_width = depthBytesPerTexel(*picked);
        if (!texel_width.has_value()) {
            return ReadbackStatus::Unsupported;
        }
        const VkImage picture = images.depthPicture();
        if (picture == VK_NULL_HANDLE) {
            return ReadbackStatus::Unsupported; // the record owns no picture to copy
        }
        format             = picked;
        source.image       = picture;
        source.aspect      = depthAspectMask(images.depthFormat());
        source.layout      = images.depthPictureLayout();
        source.extent      = VkExtent3D{ static_cast<std::uint32_t>(images.width()), static_cast<std::uint32_t>(images.height()), 1U };
        source.texel_width = *texel_width;
        return ReadbackStatus::Ok;
    };
    const auto decode = [&](const std::span<const std::byte> bytes, const ReadbackSource& source) -> std::optional<std::vector<float>> {
        // THE DECODER IS THE SDK'S TOO: one table says how many bytes a texel is, one function turns them into the
        // normalised values a probe answers with (D32/D32F arrive as their float, D16 divided by its full scale). A
        // short decode is a failure - the answer carries values only once there IS a picture.
        std::vector<float> values = decodeDepth(*format, bytes);
        if (values.size() != static_cast<std::size_t>(source.extent.width) * static_cast<std::size_t>(source.extent.height)) {
            return std::nullopt;
        }
        return values;
    };
    const auto copy = [this](ReadbackStaging& staging, const ReadbackSource& source) {
        // THE PICTURE IS THE RESOLVED SINGLE-SAMPLE IMAGE (see TargetObjects::depthPicture), never the sample buffer of a
        // multisampled target - multisampling cannot change the depths a reader sees. A BARRIER NAMES BOTH HALVES of a
        // combined image (see depthAspectMask) while the COPY names only the depth half; a combined format has no plain
        // depth copy and was refused above, so the mask is the depth bit in practice.
        return copyImageToHost(staging, source.image, source.aspect, source.layout, source.extent);
    };
    return readImage<float>(*impl, image, vn::graphics::ImageRef::Kind::Depth, peek_check, record_pick, decode, copy);
}

VN_BACKEND_VK_NS_END
