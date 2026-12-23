#include <vine/backend_vk/internal/TargetPlan.hpp>

VN_BACKEND_VK_NS_BEGIN

bool TargetDesc::operator==(const TargetDesc& other) const noexcept
{
    // The depth's readability is compared BESIDE the shape, not inside it: it is not a pipeline key (a resolve
    // attachment is dynamic state), while it does decide which images exist - so a promotion change must rebuild, and
    // two targets that differ only there must not be treated as the same build.
    return width == other.width && height == other.height && shape == other.shape && sampled_depth == other.sampled_depth;
}

TargetDecision planTarget(const TargetInstance& current, const TargetDesc& wanted) noexcept
{
    return planTarget(current.desc, current.built, wanted);
}

TargetDecision planTarget(const TargetDesc& current_desc, const bool current_built, const TargetDesc& wanted) noexcept
{
    // 1. An extent that cannot be built decides first: there is nothing to rebuild for a 0x0 target,
    //    and "resized to nothing" must stay distinguishable from "never built".
    if (wanted.width <= 0 || wanted.height <= 0) {
        return { TargetAction::Repair, RepairReason::SizeUnknown };
    }

    // 2. Compatibility changed: the attachment set's shape, or which images it owns (`sampled_depth`), and every
    //    pipeline compiled against it are no longer the same class. Rebuild wins over a simultaneous extent change.
    if (!(current_desc.shape == wanted.shape) || current_desc.sampled_depth != wanted.sampled_depth) {
        return { TargetAction::Rebuild, RepairReason::None };
    }

    // 3. Never built: the record has no attachments to draw into, so it is built here - a matching stored
    //    description is not a reason to hand back an empty record.
    if (!current_built) {
        return { TargetAction::Rebuild, RepairReason::None };
    }

    // 4. Same shape, new extent: replace the images and views, re-point the per-frame descriptors that
    //    name them, and keep every pipeline, the content slots and the full-screen program slots.
    if (current_desc.width != wanted.width || current_desc.height != wanted.height) {
        return { TargetAction::ResizeInPlace, RepairReason::None };
    }

    return { TargetAction::None, RepairReason::None };
}

VN_BACKEND_VK_NS_END
