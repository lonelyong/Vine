#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include <vine/math/Isometry3.hpp>
#include <vine/math/Vector3.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>

#include "PoseConvention.hpp"

/**
 * @brief The geometry table's private half: dimension validation and geometry equality.
 *
 * @details
 * - ONE DIMENSION RULE: `dimensionsPositive()` is what a primitive row's factory calls; the row states which
 *   components it reads, and a component it does not read is ignored exactly as the shape ignores it (`G1`).
 * - ONE EQUALITY RULE: `statesSameGeometry()` is how a replacement answers "the body already holds this", comparing the
 *   placement and the dimensions the table states (`2.36`).
 * - THE POSE CONVENTION IS NOT HERE: `PoseConvention.hpp` states the six numbers a placement is compared with and
 *   guards them, so this file reads it rather than restating it (`G1`).
 * - Nothing here is installed in the SDK: this header sits beside the kit's sources, not under `sdk/`, because it is
 *   the factories' shared half, not a capability a consumer states.
 */
namespace robotstudio::kit::detail
{

/// The tolerance used to compare two geometries' stated numbers, in millimetres and degrees.
inline constexpr double kGeometryEpsilon = 1.0e-6;

/**
 * @brief Whether every dimension a row reads is finite and positive.
 *
 * @details
 * - Only the components the row states are checked; a component the shape does not read is ignored, exactly as the
 *   shape ignores it. A zero or negative extent is the one way a primitive becomes geometry no check can use.
 *
 * @param size       The full dimensions in millimetres.
 * @param dimensions The `kDimensionX` / `kDimensionY` / `kDimensionZ` bits the row reads.
 * @return true when the read components are finite and greater than zero.
 */
inline bool dimensionsPositive(const vn::math::Vec3d& size, std::uint8_t dimensions)
{
    if (!isFinite(size)) {
        return false;
    }
    if ((dimensions & kDimensionX) != 0u && size.x <= 0.0) {
        return false;
    }
    if ((dimensions & kDimensionY) != 0u && size.y <= 0.0) {
        return false;
    }
    if ((dimensions & kDimensionZ) != 0u && size.z <= 0.0) {
        return false;
    }
    return true;
}

/**
 * @brief Whether two vectors state the same numbers within the geometry tolerance.
 *
 * @details
 * - The tolerance is stated in the units a surface carries - millimetres and degrees - because that is where a stored
 *   pose and a typed one meet: the read half decomposes a `tf` back into degrees and a form states three decimals, so
 *   an equality test at machine precision would call a round-tripped placement a change (`G4`).
 *
 * @param left  One vector, in millimetres or degrees.
 * @param right The other vector, in the same unit.
 * @return true when every component agrees within `kGeometryEpsilon`.
 */
inline bool sameNumbers(const vn::math::Vec3d& left, const vn::math::Vec3d& right)
{
    return std::abs(left.x - right.x) <= kGeometryEpsilon && std::abs(left.y - right.y) <= kGeometryEpsilon &&
           std::abs(left.z - right.z) <= kGeometryEpsilon;
}

/**
 * @brief Whether a stored geometry already states one shape and placement.
 *
 * @details
 * - ONE EQUALITY RULE FOR BOTH SLOTS: a replacement is a no-op when the placement agrees and the shape is the same
 *   shape - the same object, or the same kind with the same dimensions the table states (`2.36`). Only then may an
 *   owner answer `changed == false` and leave the document clean (`G4`).
 * - A KIND THE TABLE STATES NO DIMENSIONS FOR HAS NO IDENTITY TO COMPARE: a stored mesh carries no path and no
 *   dimensions, so two different meshes are indistinguishable and the honest answer is "not provably the same"; the
 *   owner then installs the replacement (`N` statement in `robotstudio.md`, `RS20`).
 *
 * @param current     The geometry's stored shape; borrowed.
 * @param current_tf  The geometry's stored transform, in its owner's base frame.
 * @param next        The shape an edit states; borrowed.
 * @param placement   The placement the edit states, in the owner's base frame.
 * @return true when the stored geometry already states exactly that shape and placement.
 */
inline bool statesSameGeometry(const vn::models::Shape& current, const vn::math::Isometry3d& current_tf,
                               const vn::models::Shape& next, const GeometryPlacement& placement)
{
    const GeometryPlacement current_placement = geometryPlacement(current_tf);
    if (!sameNumbers(current_placement.offset_mm, placement.offset_mm) ||
        !sameNumbers(current_placement.rotation_deg, placement.rotation_deg)) {
        return false;
    }
    if (&current == &next) {
        return true;
    }

    const GeometryTypeInfo* const current_row = geometryTypeOfShape(current);
    if (current_row == nullptr || current_row != geometryTypeOfShape(next)) {
        return false;
    }
    const std::optional<vn::math::Vec3d> current_size = geometrySize(current);
    const std::optional<vn::math::Vec3d> next_size    = geometrySize(next);
    if (!current_size.has_value() || !next_size.has_value()) {
        return false;
    }
    return sameNumbers(*current_size, *next_size);
}

} // namespace robotstudio::kit::detail
