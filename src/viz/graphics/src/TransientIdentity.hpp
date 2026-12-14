#pragma once

#include <optional>

#include <vine/graphics/Target.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief Answers whether two declared transient shapes describe the same target.
 *
 * @details
 * - A SHAPE IS WHAT THE TARGET IS BUILT FROM, so a difference here is a different target rather than an edit to one:
 *   the attachment set cannot change under a built target (see RenderTarget).
 * - ONE DEFINITION (`G1`): the plan's contradiction rule (two passes, one identity) and the compile's own reuse rule
 *   ask the same question, so they read this function instead of each spelling the fields out.
 *
 * @param left  One declared shape.
 * @param right The other declared shape.
 * @return true when both declare the same attachment set.
 */
[[nodiscard]] inline bool sameTransientShape(const TransientShape& left, const TransientShape& right) noexcept
{
    return left.colors == right.colors && left.depth == right.depth && left.depth_promotion == right.depth_promotion;
}

/**
 * @brief Answers whether two declared transient extents ask for the same size (both unset counts as the same).
 *
 * @details
 * - UNSET IS A VALUE: "the frame's area" is one declaration, so two declarations that state no extent agree - and one
 *   that states 640x400 next to one that states nothing is the contradiction the plan refuses.
 *
 * @param left  One declared extent.
 * @param right The other declared extent.
 * @return true when both are unset or both state the same width and height.
 */
[[nodiscard]] inline bool sameTransientExtent(const std::optional<Extent>& left, const std::optional<Extent>& right) noexcept
{
    if (!left.has_value() || !right.has_value()) {
        return left.has_value() == right.has_value();
    }
    return left->width == right->width && left->height == right->height;
}

/**
 * @brief Answers whether two `Target` values ask for the SAME transient target: one identity, one shape, one extent.
 *
 * @details
 * - THE IDENTITY'S OWN CONTRACT (`G4`; see Target): a transient is "shared with every pass declaring the same identity
 *   and shape", and its extent is part of what it is built at - so two declarations that differ in any of the three
 *   name two different targets, which one identity cannot be.
 *
 * @param left  One declaration.
 * @param right The other declaration.
 * @return true when both are transient declarations of one identity, shape and extent.
 */
[[nodiscard]] inline bool sameTransientTarget(const Target& left, const Target& right) noexcept
{
    return left.isTransient() && right.isTransient() && left.name() == right.name() &&
           sameTransientShape(left.shape().value_or(TransientShape{}), right.shape().value_or(TransientShape{})) &&
           sameTransientExtent(left.extent(), right.extent());
}

} // namespace detail

VN_GRAPHICS_NS_END
