#pragma once

#include <cmath>

#include <QLocale>
#include <QString>

#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>

namespace robotstudio
{

/// The tolerance of a field that shows three decimals: a limit, a dimension, an offset, a rotation.
inline constexpr double kFieldTolerance = 1.0e-3;
/// The decimals an axis field shows, and the tolerance that decides whether one was edited.
inline constexpr int    kAxisDecimals  = 6;
inline constexpr double kAxisTolerance = 1.0e-6;
/// The tolerance that decides whether the MODEL moved a stored value since it was read; a state comparison, not an edit.
inline constexpr double kStateTolerance = 1.0e-6;

/**
 * @brief Whether a field's number differs from the definition's by more than the field can show.
 *
 * @param field     The value the field holds.
 * @param stated    The value the definition holds.
 * @param tolerance The field's precision.
 * @return true when the field states something the definition does not.
 */
inline bool differs(double field, double stated, double tolerance)
{
    return std::abs(field - stated) > tolerance;
}

/**
 * @brief Whether any component of two triples differs by more than a tolerance.
 *
 * @param field     The triple a page states.
 * @param stated    The triple the definition holds.
 * @param tolerance The precision to compare with.
 * @return true when at least one component differs.
 */
inline bool tripleDiffers(const vn::math::Vec3d& field, const vn::math::Vec3d& stated, double tolerance)
{
    return differs(field.x, stated.x, tolerance) || differs(field.y, stated.y, tolerance) ||
           differs(field.z, stated.z, tolerance);
}

/**
 * @brief A number as a table states it: four significant digits in the user's locale.
 *
 * @param value The number.
 * @return The formatted number.
 */
inline QString briefNumber(double value)
{
    return QLocale().toString(value, 'g', 4);
}

/**
 * @brief A point from a vector: the kit states `Vec3d`, the command layer carries `Point3d`.
 *
 * @param value The vector.
 * @return The same numbers as a point.
 */
inline vn::math::Point3d pointOf(const vn::math::Vec3d& value)
{
    return { value.x, value.y, value.z };
}

/**
 * @brief One component of a triple, addressed in x/y/z order.
 *
 * @param value The triple.
 * @param index 0 = x, 1 = y, 2 = z.
 * @return The component, assignable.
 */
inline double& componentOf(vn::math::Vec3d& value, int index)
{
    return index == 0 ? value.x : index == 1 ? value.y : value.z;
}

/**
 * @brief One component of a triple, read in x/y/z order.
 *
 * @param value The triple.
 * @param index 0 = x, 1 = y, 2 = z.
 * @return The component.
 */
inline double componentOf(const vn::math::Vec3d& value, int index)
{
    return index == 0 ? value.x : index == 1 ? value.y : value.z;
}

} // namespace robotstudio
