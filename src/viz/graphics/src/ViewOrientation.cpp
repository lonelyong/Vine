#include <vine/graphics/ViewOrientation.hpp>

#include <cmath>

VN_GRAPHICS_NS_BEGIN

namespace
{

/// Smallest vector length treated as a direction rather than as a zero vector.
constexpr double kMinDirectionLength  = 1.0e-9;
/// Largest deviation from unit length accepted as a unit vector.
constexpr double kUnitTolerance       = 1.0e-6;
/// Largest absolute dot product accepted between two unit vectors of an orientation.
constexpr double kOrthogonalTolerance = 1.0e-6;

} // namespace

std::optional<ViewOrientation> ViewOrientation::from(const Vec3d& eye_direction, const Vec3d& up) noexcept
{
    if (!eye_direction.isFinite() || !up.isFinite()) {
        return std::nullopt;
    }
    const double direction_length = eye_direction.length();
    if (!(direction_length > kMinDirectionLength)) {
        return std::nullopt;
    }

    const Vec3d  direction = eye_direction * (1.0 / direction_length);
    const Vec3d  projected = up - direction * up.dot(direction);
    const double up_length = projected.length();
    if (!(up_length > kMinDirectionLength)) {
        return std::nullopt; // up is zero or parallel to the view direction
    }

    return ViewOrientation{ direction, projected * (1.0 / up_length) };
}

bool ViewOrientation::isValid() const noexcept
{
    if (!eye_direction.isFinite() || !up.isFinite()) {
        return false;
    }
    const double direction_length = eye_direction.length();
    const double up_length        = up.length();
    if (std::abs(direction_length - 1.0) > kUnitTolerance || std::abs(up_length - 1.0) > kUnitTolerance) {
        return false;
    }
    return std::abs(eye_direction.dot(up)) <= kOrthogonalTolerance;
}

VN_GRAPHICS_NS_END
