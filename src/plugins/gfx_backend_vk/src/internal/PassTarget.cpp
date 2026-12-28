#include <vine/backend_vk/internal/PassTarget.hpp>

#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/WindowTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

PassTarget PassTarget::forTarget(std::shared_ptr<TargetObjects> images, std::shared_ptr<TargetObjects> lender_hold) noexcept
{
    PassTarget target;
    if (images == nullptr) {
        return target; // a build that answered nothing names nothing (see TargetTable::ensure)
    }
    target.extent_      = VkExtent2D{ static_cast<std::uint32_t>(images->width()), static_cast<std::uint32_t>(images->height()) };
    target.images_      = std::move(images);
    target.lender_hold_ = std::move(lender_hold);
    // THE RECORD OWNS THE COMPATIBILITY AND THIS HANDLE KEEPS IT ALIVE: no per-pass copy of its format vectors.
    target.compatibility_ = &target.images_->desc.shape;
    return target;
}

PassTarget PassTarget::forWindow(WindowTarget& window) noexcept
{
    PassTarget target;
    target.window_  = &window;
    target.extent_  = VkExtent2D{ window.width(), window.height() };
    target.compatibility_ = &window.compatibility();
    return target;
}

TargetObjects* PassTarget::borrowedDepthLender() const noexcept
{
    return images_ != nullptr && images_->borrowsDepth() ? lender_hold_.get() : nullptr;
}

bool PassTarget::isMultisampled() const noexcept
{
    return images_ != nullptr && images_->isMultisampled();
}

bool PassTarget::holdsPicture() const noexcept
{
    if (images_ == nullptr) {
        // THE ACQUIRED IMAGE HOLDS THE PRESENTATION ENGINE'S CONTENT, never a picture the host asked to keep: the first
        // pass into it clears, and a later pass of the same frame uses `FrameRecording::window_written` instead.
        return false;
    }
    return !images_->fresh.load(std::memory_order_relaxed);
}

void PassTarget::begin(const VolkDeviceTable& table, const VkCommandBuffer commands, const PassAttachmentOps& ops, BarrierTally* const tally) const
{
    if (images_ != nullptr) {
        // THE RESOLVE IS THE FRAME'S ANSWER (see markLaterWriter): the last pass into this set is the one whose samples
        // nothing reads again, so it is the one that resolves them.
        images_->beginPass(table, commands, ops, !has_later_writer_, tally);
        return;
    }
    if (window_ != nullptr) {
        window_->beginPass(commands, ops, tally);
    }
}

void PassTarget::end(const VolkDeviceTable& table, const VkCommandBuffer commands) const noexcept
{
    if (images_ != nullptr) {
        images_->endPass(table, commands);
        return;
    }
    if (window_ != nullptr) {
        window_->endPass(commands);
    }
}

void PassTarget::rewind() const noexcept
{
    if (images_ != nullptr) {
        // THE WINDOW HALF OWES NOTHING (see the header): its image is given back, and the next acquire states its own
        // starting layout.
        images_->resetLayouts();
    }
}

VN_BACKEND_VK_NS_END
