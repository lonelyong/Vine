#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/backend_vk_global.hpp>
#include <vine/graphics/RenderTarget.hpp>

/**
 * @brief What has to happen to a render target this frame, as a pure function of what it is and what
 * the frame wants - and the depth plan that goes with it.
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
 *   - nothing usable arrived yet (a target laid out at 0x0, or a target whose attachments were
 *     invalidated): it must not be drawn into, and the condition must be distinguishable from "the
 *     target is gone".
 * - Written as a decision function, the caller cannot accidentally take the expensive path (the value
 *   has to say Rebuild), the "resize must not recompile" requirement becomes observable - a resize
 *   phase asserts the rebuild counters do not move - and the whole table is testable without a device.
 * - DEPTH IS THE OTHER HALF, and it is derived rather than stored because three facts interact:
 *   promotion (the depth may be sampled), borrowing (another target's depth image is used as this
 *   one's attachment) and preservation (a pass LOADs the depth an earlier pass wrote). All three change
 *   the attachment's initial layout, and a target whose promotion was revoked by any depth-preserving
 *   pass must stop being bindable as a texture. One function decides all three, so the three cannot
 *   disagree.
 */
VN_BACKEND_VK_NS_BEGIN

/** @brief What to do with an off-screen target this frame. */
enum class TargetAction : std::uint8_t
{
    None,          // Usable as it is.
    Repair,        // No GPU object changes: a zero extent is refused; a fresh/invalidated set's first pass clears.
    ResizeInPlace, // Same shape, new extent: replace images/views and let the per-frame descriptors re-point.
    Rebuild,       // The shape changed: rebuild images/views; pipelines for the old shape are never asked for again.
};

/** @brief Why no GPU object has to change (see TargetDecision). */
enum class RepairReason : std::uint8_t
{
    None,        // Not a repair.
    SizeUnknown, // The extent is not usable (0 in either dimension), so nothing can be built.
    Bootstrap,   // Freshly built or invalidated: the first pass in must clear (an UNDEFINED image cannot be
                 // loaded).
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
    TargetDesc    desc;                             // The description the current attachments were built for.
    std::uint64_t generation{ 0 };                  // Bumped every time the attachments were replaced.
    bool          built{ false };                   // Attachments exist for desc.
    bool          attachments_invalidated{ false }; // They exist but no longer describe anything usable.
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
 *   and a shape change also decides before the load-op repairs - "the first pass in clears" is an
 *   instruction about attachments, and a rebuild replaces the attachments it describes (the rebuilt
 *   set carries `fresh`, so its first pass clears without a repair action).
 *
 * @param current What the backend has now.
 * @param wanted What this frame wants.
 * @return The action to take, and its reason when it is a repair.
 */
VN_BACKEND_VK_API TargetDecision planTarget(const TargetInstance& current, const TargetDesc& wanted) noexcept;

/** @brief The depth facts a target's plan is derived from. */
struct DepthFacts {
    bool        has_depth{ false };                // The target has a depth attachment.
    bool        promotion{ false };                // The host asked for a sampleable depth.
    bool        borrowed{ false };                 // The depth attachment is another target's image.
    const void* source{ nullptr };                 // The lender, when borrowed.
    bool        any_pass_preserves_depth{ false }; // Some pass of this target depth-LOADs what an earlier pass
                                                   // wrote.
};

/** @brief The depth plan for one target. */
struct DepthPlan {
    bool        has_depth{ false };  // There is a depth attachment.
    bool        sampleable{ false }; // Shaders may sample it (promotion survived, nothing preserves it).
    bool        borrowed{ false };   // It is the lender's image; the policy is the lender's.
    bool        preserve{ false };   // A pass depends on the depth an earlier pass wrote.
    const void* source{ nullptr };   // The lender, when borrowed.
};

/** @brief Derives the depth plan from the facts that interact (see the file note).
 *
 * @param facts Depth facts of the target and of this frame's passes.
 * @return The plan: a borrowed depth is never sampleable and is always preserved (its passes read the
 *         lender's depth and must never clear it); an own depth is sampleable only while promotion
 *         survives - any depth-preserving pass revokes it.
 */
VN_BACKEND_VK_API DepthPlan depthPlan(const DepthFacts& facts) noexcept;

VN_BACKEND_VK_NS_END
