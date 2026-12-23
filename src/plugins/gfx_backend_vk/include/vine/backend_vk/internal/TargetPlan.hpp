#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/backend_vk_global.hpp>
#include <vine/graphics/RenderTarget.hpp>

/**
 * @brief What has to happen to a render target this frame, as a pure function of what it is and what
 * the frame wants.
 *
 * @details
 * - WHY A FUNCTION AND NOT A CODE PATH. "The target changed" hides three different events whose costs
 *   differ by two orders of magnitude, and only one of them may lose anything:
 *   - the SHAPE changed (attachment count / colour formats / depth format / samples / render pass
 *     structure): the compatibility class really changed, so the images and views are rebuilt and every
 *     pipeline compiled against the old shape is simply never asked for again;
 *   - the EXTENT changed: the only thing that actually has to be replaced is the images and the views,
 *     plus the per-frame descriptors that name those views - the pipelines, the content slots and the
 *     full-screen program slots must NOT be rebuilt, because a viewport is dynamic state and every
 *     full-screen fragment stage samples by uv. Rebuilding them is what a resize used to cost (measured:
 *     ~26 ms per program slot, ~133 ms for a maximize);
 *   - nothing usable arrived yet (a target laid out at 0x0, or one whose first build failed): it must not be
 *     drawn into, and the condition must be distinguishable from "the target is gone".
 * - Written as a decision function, the caller cannot accidentally take the expensive path (the value
 *   has to say Rebuild), the "resize must not recompile" requirement becomes observable - a resize
 *   phase asserts the rebuild counters do not move - and the whole table is testable without a device.
 * - DEPTH READABILITY IS A BUILD INPUT, NOT A SEPARATE PLAN: `TargetDesc::sampled_depth` travels beside the
 *   shape (it decides which images exist and whether a promotion change rebuilds) while borrowing belongs to
 *   `TargetTable` / `TargetObjects` (the lender's record is what an attachment names). The retired standalone
 *   depth policy was never consulted by production and has been removed rather than kept as a second answer.
 */
VN_BACKEND_VK_NS_BEGIN

/** @brief What to do with an off-screen target this frame. */
enum class TargetAction : std::uint8_t
{
    None,          // Usable as it is.
    Repair,        // No GPU object changes: a zero extent is refused; a never-built set's first pass clears.
    ResizeInPlace, // Same shape, new extent: replace images/views and let the per-frame descriptors re-point.
    Rebuild,       // The shape changed: rebuild images/views; pipelines for the old shape are never asked for again.
};

/** @brief Why no GPU object has to change (see TargetDecision). */
enum class RepairReason : std::uint8_t
{
    None,        // Not a repair.
    SizeUnknown, // The extent is not usable (0 in either dimension), so nothing can be built.
    Bootstrap,   // Never built: the first pass in must clear (an UNDEFINED image cannot be loaded).
};

/**
 * @brief A target as the frame wants it: an extent plus its render-pass compatibility.
 *
 * @details
 * - What a resize may NOT be allowed to hide here is an extent: pixel size is a runtime resource, not
 *   an identity. What it MUST contain is everything a rebuild really depends on - which is exactly
 *   `RenderPassCompatibility` (attachment formats, the depth format or its absence, the sample count
 *   and the render-pass structure), the same value a pipeline key's compatibility half is built from.
 *   One type, so a target and a pipeline cannot describe different compatibility classes for one pass.
 * - The device formats travel beside the engine's spelling because only the device layer can fill them,
 *   and only they tell two compatibility classes apart that the engine's vocabulary calls the same thing (an
 *   sRGB surface and a linear RGBA8 image are both "RGBA8"; see RenderPassCompatibility).
 */
struct VN_BACKEND_VK_API TargetDesc {
    int         width{ 0 };  // Extent in device pixels (0 = not known yet).
    int         height{ 0 }; // Extent in device pixels (0 = not known yet).
    RenderPassCompatibility shape; // Attachment formats, depth, samples and the pass structure.
    /// Whether a shader may READ the depth (RenderTarget::setDepthPromotion; false for a target that only draws into it).
    bool sampled_depth{ false };

    /** @brief Compares extent, shape and whether the depth is read. */
    bool operator==(const TargetDesc& other) const noexcept;
};

/** @brief What the backend currently has for a target. */
struct TargetInstance {
    TargetDesc desc;  // The description the current attachments were built for.
    bool       built{ false }; // Attachments exist for desc.
};

/** @brief The plan for one target. */
struct TargetDecision {
    TargetAction action{ TargetAction::None }; // What to do.
    RepairReason reason{ RepairReason::None }; // Why, when action is Repair.
};

/** @brief Decides what has to happen to @p current so it can serve @p wanted.
 *
 * @details
 * - Precedence is deliberate: an unusable extent decides before a shape change (there is nothing to
 *   rebuild for a 0x0 target), a shape change decides before a resize (compatibility wins over extent),
 *   and a shape change also decides before the bootstrap repair - "the first pass in clears" is an
 *   instruction about attachments, and a rebuild replaces the attachments it describes (the rebuilt
 *   set carries `fresh`, so its first pass clears without a repair action).
 *
 * @param current What the backend has now.
 * @param wanted What this frame wants.
 * @return The action to take, and its reason when it is a repair.
 */
VN_BACKEND_VK_API TargetDecision planTarget(const TargetInstance& current, const TargetDesc& wanted) noexcept;

/**
 * @brief Decides what has to happen to @p current_desc so it can serve @p wanted, without a copy of either value.
 *
 * @details
 * - THE PRODUCTION FORM OF @ref planTarget: the table holds the built description and builds a reusable wanted
 *   description, so the values stay in place and a steady frame does no allocation for the decision. The value
 *   overload above keeps the test shape and forwards here.
 * - A DEPTH PROMOTION CHANGE IS A SHAPE CHANGE FOR THIS PURPOSE: @p current_desc and @p wanted may differ only in
 *   `TargetDesc::sampled_depth` (`RenderTarget::setDepthPromotion`): one owns a resolve picture and the other does
 *   not, so the images are rebuilt even when the extent is unchanged.
 *
 * @param current_desc  The description the current attachments were built for.
 * @param current_built Whether the current attachments exist.
 * @param wanted        What this frame wants.
 * @return The action to take, and its reason when it is a repair.
 */
VN_BACKEND_VK_API TargetDecision
planTarget(const TargetDesc& current_desc, bool current_built, const TargetDesc& wanted) noexcept;

VN_BACKEND_VK_NS_END
