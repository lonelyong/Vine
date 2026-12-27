#pragma once
#include "graphics_global.hpp"

#include <optional>

#include <vine/math/Vector3.hpp>

VN_GRAPHICS_NS_BEGIN

using vn::math::Vec3d;

/**
 * @brief A camera VIEW ORIENTATION as a value: where the eye sits around the target and which way is up.
 *
 * @details
 * - It describes the VIEW, not the camera and not the full camera state: `eye_direction` is the unit vector from the
 *   target towards the eye, and `up` is the unit vector perpendicular to it. The orbit centre, distance, projection
 *   and orthographic window stay with the camera/manipulator and are never part of this value.
 * - Construct one with `from()`, which orthogonalises and normalises @p up; the fields are public so a caller can
 *   copy or inspect a value, while `isValid()` states the invariant a consumer checks before applying it.
 * - A value is the input of `CameraManipulator::orientTo()`: the navigation layer applies it, and an invalid value
 *   is refused whole rather than repaired into an unrequested view (`G4`).
 *
 * @note
 * - The world convention is the navigation layer's: right-handed, Z-up. This type adds no second world frame.
 */
struct VN_GRAPHICS_API ViewOrientation {
    /// Unit direction from the target towards the eye.
    Vec3d eye_direction{};
    /// Unit up vector perpendicular to @ref eye_direction.
    Vec3d up{};

    /**
     * @brief Builds a valid orientation from an eye direction and a preferred up vector.
     *
     * @details
     * - @p eye_direction only has to be finite and non-zero; it is normalised. @p up is projected onto the plane
     *   perpendicular to the direction and normalised, so a non-orthogonal up is accepted as long as it is not
     *   parallel to the direction.
     * - A zero/non-finite input, or an up parallel to the direction, answers `std::nullopt`: the caller's request
     *   cannot name a view orientation and is refused rather than given a fabricated roll.
     *
     * @param eye_direction Direction from the target towards the eye (non-zero finite vector).
     * @param up Preferred up direction (non-zero, not parallel to @p eye_direction).
     * @return The canonical orientation, or `std::nullopt` when the pair cannot define one.
     */
    static std::optional<ViewOrientation> from(const Vec3d& eye_direction, const Vec3d& up) noexcept;

    /**
     * @brief Checks the invariants a consumer may rely on: finite unit vectors perpendicular to each other.
     *
     * @return true when both vectors are finite, unit length and perpendicular.
     */
    bool isValid() const noexcept;

    /**
     * @brief Compares every field exactly.
     *
     * @param other Orientation to compare with.
     * @return true when both vectors are equal field by field.
     */
    friend bool operator==(const ViewOrientation&, const ViewOrientation&) noexcept = default;
};

VN_GRAPHICS_NS_END
