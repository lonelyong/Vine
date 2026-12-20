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
#include <vine/backend_vk/internal/ImageLayout.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ReadbackStaging.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/graphics/FrameGate.hpp>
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

    const StagingRunResult run = staging.run(impl->queue, impl->queue_submit);
    if (!run.ran()) {
        // The mechanism hands back the VkResults so the session-level fact is classified where every other queue call
        // is (see noteDeviceLost); the read itself answers Failed like any other failed transfer.
        (void)impl->noteDeviceLost(run.submit, "vkQueueSubmit");
        (void)impl->noteDeviceLost(run.wait, "vkWaitForFences");
        return std::nullopt;
    }
    return staging.bytes();
}

vn::graphics::ColorReadback Device::readColorImage(const vn::graphics::ImageRef& image)
{
    // ONE ANSWER: a refusal is a status with NO picture, so a refused read cannot hand out bytes it never wrote.
    const auto fail = [](const ReadbackStatus reason) { return vn::graphics::ColorReadback{ reason, {} }; };

    if (image.kind() != vn::graphics::ImageRef::Kind::Color) {
        return fail(ReadbackStatus::Invalid); // the wrong verb for this image
    }
    const vn::graphics::RenderTarget* target     = image.target();
    const int                         attachment = image.attachment();

    // A READBACK ASKED FROM INSIDE A FRAME WOULD WAIT FOR THAT SAME FRAME (see DeviceCore::body_gate): it is refused,
    // not hung. `Failed` says the verb did not run; a hook or a sink calling back into the device is a host protocol
    // violation, not a device fact worth a report on the frame's diagnostic channel.
    if (impl->body_gate.heldByThisThread()) {
        return fail(ReadbackStatus::Failed);
    }
    if (!initialized()) {
        return fail(ReadbackStatus::Failed);
    }
    if (target == nullptr) {
        return fail(ReadbackStatus::Invalid);
    }

    // THE ANSWERS A SNAPSHOT CAN GIVE COME BEFORE THE WAIT: a target this device never built, an attachment that does
    // not exist, a picture no pass has drawn, a format the readback contract does not serve - and the device's own
    // ability to copy to the host at all, which is a property of its memory types rather than of this target. A frame
    // may rebuild the target while this verb waits below, so every answer is checked AGAIN under the gate; this pass
    // only spares the device the stop, which is the rule a refusal owes a caller.
    {
        // A VALUE, NOT THE RECORD (see TargetTable::peek): the record is rebuilt in place and destroyed outside the
        // table, so a field read through a borrowed pointer has no synchronisation to point at (audit A3-01). One
        // snapshot under the table's own lock answers every refusal below, and nothing here keeps a piece of the
        // record across the wait that follows.
        const TargetTable::Peek peek = impl->target_table.peek(target);
        if (!peek.built) {
            return fail(ReadbackStatus::NotReady);
        }
        if (attachment < 0 || static_cast<std::size_t>(attachment) >= peek.shape.color_formats.size()) {
            return fail(ReadbackStatus::Invalid);
        }
        if (peek.fresh) {
            // BUILT IS NOT DRAWN: the images exist now that `setRenderTarget` builds the announce, but their
            // contents are UNDEFINED until a pass writes them, and "undefined" is not a picture. Asked after the
            // range check, so an index the target does not have is Invalid whether or not anything drew.
            return fail(ReadbackStatus::NotReady);
        }
        if (!colorBytesPerTexel(peek.shape.color_formats[static_cast<std::size_t>(attachment)]).has_value()) {
            return fail(ReadbackStatus::Unsupported);
        }
        if (!impl->allocator.supportsHostVisible()) {
            return fail(ReadbackStatus::Unsupported); // no host-visible coherent type: this device cannot copy to the host
        }
    }

    // THE WAIT THE DEVICE NAMES FOR THE HOST, AND IT IS COUNTED (see DeviceCore::body_gate): with several drivers,
    // "between frames" is not a moment the host can see, so the gate says "no frame body runs while this verb runs" -
    // it waits for the frames in flight, not for a session. THE COMMAND MACHINERY IS THE READBACK'S OWN (see
    // ReadbackStaging): nothing here borrows a driver's command pool, fence or ring.
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        return fail(ReadbackStatus::Failed); // the guard above covers this thread; a refused gate is still a refusal
    }
    {
        // ONE COUNTED DEVICE STOP per readback (F7): this is the counter the host reads, and the same counter the
        // retired backend raised with its readback idle (G6). A refusal answered above never reaches this line.
        impl->noteDeviceWait();
    }
    if (!initialized()) {
        return fail(ReadbackStatus::Failed); // the device went down while this verb waited for the gate
    }

    // THE AUTHORITATIVE LOOK: the frames that ran while this verb waited may have rebuilt or replaced the target.
    const std::shared_ptr<TargetObjects> entry = impl->target_table.lookup(target);
    if (entry == nullptr || !entry->built()) {
        return fail(ReadbackStatus::NotReady);
    }
    TargetObjects& images = *entry;
    if (attachment < 0 || static_cast<std::size_t>(attachment) >= images.colorCount()) {
        return fail(ReadbackStatus::Invalid);
    }
    if (images.fresh.load(std::memory_order_relaxed)) {
        return fail(ReadbackStatus::NotReady); // built but never drawn (see the pre-gate check's note)
    }

    // ONE TABLE SAYS WHAT A COLOUR READBACK IS, and it is the SDK's - the same one a host indexes the answer with, so
    // the copy and the reader cannot disagree about a texel's width. An 8-bit attachment is one byte per channel (1, 2
    // or 4), so a mask reads back like a picture does; a float format has no packing there and is refused before the
    // device stops.
    const std::size_t                  attachment_index = static_cast<std::size_t>(attachment);
    const std::optional<std::uint32_t> texel_width      = colorBytesPerTexel(images.desc.shape.color_formats[attachment_index]);
    if (!texel_width.has_value()) {
        return fail(ReadbackStatus::Unsupported);
    }

    const VkExtent3D   extent{ static_cast<std::uint32_t>(images.width()), static_cast<std::uint32_t>(images.height()), 1U };
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(extent.width) * static_cast<VkDeviceSize>(extent.height) * static_cast<VkDeviceSize>(*texel_width);

    // THE COPY MECHANISM IS ReadbackStaging's (its own command pool and fence, the staging buffer, submit, wait,
    // mapping); this function says WHAT to copy and what the bytes mean. Where each picture is stays this backend's
    // knowledge (the per-image `color_layouts` records), which `copyImageToHost` reads.
    ReadbackStaging      staging;
    const StagingRefusal opened = staging.open(impl->device_table, impl->device, impl->allocator, impl->queue_family, bytes);
    if (opened == StagingRefusal::Unsupported) {
        return fail(ReadbackStatus::Unsupported); // no host-visible coherent memory: this device cannot copy to the host
    }
    if (opened != StagingRefusal::Ok) {
        return fail(ReadbackStatus::Failed);
    }

    const std::optional<std::span<const std::byte>> copied =
        copyImageToHost(staging, images.colors[attachment_index], VK_IMAGE_ASPECT_COLOR_BIT, images.color_layouts[attachment_index], extent);
    if (!copied.has_value() || copied->size() != static_cast<std::size_t>(bytes)) {
        return fail(ReadbackStatus::Failed); // a copy that is not a whole picture is not a picture of anything
    }

    // THE ANSWER OWNS THE PICTURE, and it is built only once there IS one: a refusal hands back an empty vector, so a
    // caller cannot read bytes this call never wrote (the SDK's rule, see ReadbackResult).
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(bytes));
    std::memcpy(pixels.data(), copied->data(), static_cast<std::size_t>(bytes));
    return vn::graphics::ColorReadback{ ReadbackStatus::Ok, std::move(pixels) };
}

vn::graphics::DepthReadback Device::readDepthImage(const vn::graphics::ImageRef& image)
{
    // ONE ANSWER, like the colour readback: a refusal carries no picture at all (see RenderDevice::readDepthImage).
    const auto fail = [](const ReadbackStatus reason) { return vn::graphics::DepthReadback{ reason, {} }; };

    if (image.kind() != vn::graphics::ImageRef::Kind::Depth) {
        return fail(ReadbackStatus::Invalid); // the wrong verb for this image
    }
    const vn::graphics::RenderTarget* target = image.target();

    // A READBACK ASKED FROM INSIDE A FRAME WOULD WAIT FOR THAT SAME FRAME (see DeviceCore::body_gate): refused, not
    // hung (the colour readback says the same; `Failed` means the verb did not run).
    if (impl->body_gate.heldByThisThread()) {
        return fail(ReadbackStatus::Failed);
    }
    if (!initialized()) {
        return fail(ReadbackStatus::Failed);
    }
    if (target == nullptr) {
        return fail(ReadbackStatus::Invalid);
    }

    // THE ANSWERS A SNAPSHOT CAN GIVE COME BEFORE THE WAIT, and every one of them is checked again under the gate below
    // (a frame may rebuild the target while this verb waits). A BORROWED DEPTH NAMES NOTHING ON THIS TARGET - the image
    // belongs to the lender (RenderTarget::shareDepth) - so the caller's fix is to read the SOURCE target, and the
    // answer is `Invalid` rather than "this device cannot read depth". D24 is Vulkan's COMBINED depth/stencil format
    // with no plain depth copy, so it is refused rather than decoded into numbers that look like depths and are not.
    {
        // THE SAME VALUE-OF-RECORD RULE as readColorImage's phase one (see TargetTable::peek), and the depth format is
        // the one the ATTACHMENTS were built with rather than whatever the host object declares now: the hint has to
        // describe the image a copy would read.
        const TargetTable::Peek peek = impl->target_table.peek(target);
        if (!peek.built) {
            return fail(ReadbackStatus::NotReady);
        }
        if (target->depthSource() != nullptr) {
            return fail(ReadbackStatus::Invalid);
        }
        if (!peek.shape.depth_format.has_value()) {
            return fail(ReadbackStatus::Invalid);
        }
        if (peek.shape.samples > 1U && !peek.sampled_depth) {
            // A MULTISAMPLED DEPTH DECLARED UNREAD HAS NO SINGLE-SAMPLE PICTURE TO COPY (RenderTarget::setDepthPromotion):
            // the only image is the sample buffer, which no copy may name. The answer is permanent for this declaration,
            // so it is `Unsupported` rather than `NotReady` and is given before the wait.
            return fail(ReadbackStatus::Unsupported);
        }
        if (peek.fresh) {
            return fail(ReadbackStatus::NotReady); // built but never drawn: the depth is UNDEFINED
        }
        if (!depthBytesPerTexel(*peek.shape.depth_format).has_value()) {
            return fail(ReadbackStatus::Unsupported);
        }
        if (!impl->allocator.supportsHostVisible()) {
            return fail(ReadbackStatus::Unsupported); // no host-visible coherent type: this device cannot copy to the host
        }
    }

    // THE WAIT THE DEVICE NAMES FOR THE HOST, AND IT IS COUNTED, exactly as in readColorImage: the frames in flight are
    // what the gate waits for, and the command machinery below is the readback's own (see ReadbackStaging).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        return fail(ReadbackStatus::Failed); // the guard above covers this thread; a refused gate is still a refusal
    }
    {
        impl->noteDeviceWait();
    }
    if (!initialized()) {
        return fail(ReadbackStatus::Failed); // the device went down while this verb waited for the gate
    }

    // THE AUTHORITATIVE LOOK: the frames that ran while this verb waited may have rebuilt or replaced the target.
    const std::shared_ptr<TargetObjects> entry = impl->target_table.lookup(target);
    if (entry == nullptr || !entry->built()) {
        return fail(ReadbackStatus::NotReady);
    }
    if (target->depthSource() != nullptr) {
        return fail(ReadbackStatus::Invalid); // a borrowed depth is the lender's image (see the pre-gate note)
    }
    TargetObjects& images = *entry;

    // ONE SOURCE FOR THE DEPTH FORMAT: the shape the ATTACHMENTS were built with, never `RenderTarget::depthFormat()`
    // (that is the host's current declaration, which may have changed since the build while the image did not). The
    // same value decides the texel width, the aspect mask and the decode, so the three cannot disagree.
    const std::optional<vn::graphics::RenderTarget::DepthFormat> format = images.desc.shape.depth_format;
    if (!format.has_value()) {
        return fail(ReadbackStatus::Invalid); // no depth attachment at all: the request names nothing
    }
    if (!images.hasDepthPicture()) {
        return fail(ReadbackStatus::Unsupported); // a multisampled depth declared unread: nothing was resolved into a picture
    }
    if (images.fresh.load(std::memory_order_relaxed)) {
        return fail(ReadbackStatus::NotReady); // built but never drawn (see the pre-gate check's note)
    }
    const std::optional<std::uint32_t> texel_width = depthBytesPerTexel(*format);
    if (!texel_width.has_value()) {
        return fail(ReadbackStatus::Unsupported);
    }

    const VkExtent3D   extent{ static_cast<std::uint32_t>(images.width()), static_cast<std::uint32_t>(images.height()), 1U };
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(extent.width) * static_cast<VkDeviceSize>(extent.height) * static_cast<VkDeviceSize>(*texel_width);

    ReadbackStaging      staging;
    const StagingRefusal opened = staging.open(impl->device_table, impl->device, impl->allocator, impl->queue_family, bytes);
    if (opened == StagingRefusal::Unsupported) {
        return fail(ReadbackStatus::Unsupported); // no host-visible coherent memory: this device cannot copy to the host
    }
    if (opened != StagingRefusal::Ok) {
        return fail(ReadbackStatus::Failed);
    }

    // THE PICTURE IS THE RESOLVED SINGLE-SAMPLE IMAGE (see TargetObjects::depthPicture), never the sample buffer of a
    // multisampled target - multisampling cannot change the depths a reader sees. A BARRIER NAMES BOTH HALVES of a
    // combined image (see depthAspectMask) while the COPY names only the depth half; a combined format has no plain
    // depth copy and was refused above, so the mask is the depth bit in practice.
    const std::optional<std::span<const std::byte>> copied =
        copyImageToHost(staging, images.depthPicture(), depthAspectMask(images.depthFormat()), images.depthPictureLayout(), extent);
    if (!copied.has_value()) {
        return fail(ReadbackStatus::Failed);
    }

    // THE DECODER IS THE SDK'S TOO: one table says how many bytes a texel is, one function turns them into the
    // normalised values a probe answers with (D32/D32F arrive as their float, D16 divided by its full scale). A copy
    // that is not a whole image is not a picture of anything, so a short decode is a failure - and the answer carries
    // the values only once there IS a picture.
    std::vector<float> values = decodeDepth(*format, *copied);
    if (values.size() != static_cast<std::size_t>(extent.width) * static_cast<std::size_t>(extent.height)) {
        return fail(ReadbackStatus::Failed);
    }
    return vn::graphics::DepthReadback{ ReadbackStatus::Ok, std::move(values) };
}

VN_BACKEND_VK_NS_END
