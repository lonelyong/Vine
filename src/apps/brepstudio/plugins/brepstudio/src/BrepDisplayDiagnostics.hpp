#pragma once

#include <cmath>
#include <string>

#include <vine/Format.hpp>
#include <vine/String.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/math/Point3.hpp>

namespace brepstudio
{

/// Absolute coordinate (model millimetres) past which a tessellated display box names corrupt data, not a model.
inline constexpr double kCorruptDisplayCoordinate = 1.0e12;

/**
 * @brief Reports whether a world-space bounding box can only come from corrupt tessellation data.
 *
 * @details
 * - No authored CAD model reaches @ref kCorruptDisplayCoordinate millimetres (a million kilometres); an
 *   uninitialised `Poly_Triangulation` node the OCCT 8.0.2 mesher can leave (`detail::sanitizeFaceTriangulation`,
 *   `.ai/design/brep-operations.md` P11) is non-finite or orders of magnitude beyond it.
 * - Finiteness is checked apart from `Aabb::isValid()`: every comparison with NaN is false, so `isValid()` answers
 *   true for a NaN box. An empty (invalid) box means "no content" rather than corruption and answers false.
 *
 * @param bounds World-space box to inspect.
 * @return true when any corner coordinate is non-finite or outside +/- @ref kCorruptDisplayCoordinate.
 */
inline bool brepDisplayBoundsLookCorrupt(const vn::geom::spatial::Aabbd& bounds)
{
    if (!bounds.isValid()) {
        return false;
    }
    const auto   low    = bounds.min();
    const auto   high   = bounds.max();
    const double values[6] = { low.x, low.y, low.z, high.x, high.y, high.z };
    for (const double value : values) {
        if (!std::isfinite(value) || value > kCorruptDisplayCoordinate || value < -kCorruptDisplayCoordinate) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Formats a world-space box for one log line.
 *
 * @details
 * - `(minx, miny, minz) .. (maxx, maxy, maxz)` for a valid box; `(empty)` for the inverted no-content sentinel, so
 *   a log never prints the sentinel's numeric extremes as if they were coordinates.
 *
 * @param bounds Box to format.
 * @return The text, as a std::string for the `VN_LOG*` macros' format arguments.
 */
inline std::string brepBoundsText(const vn::geom::spatial::Aabbd& bounds)
{
    if (!bounds.isValid()) {
        return "(empty)";
    }
    const auto low  = bounds.min();
    const auto high = bounds.max();
    return vn::format(u8"({}, {}, {}) .. ({}, {}, {})", low.x, low.y, low.z, high.x, high.y, high.z).as_std_str();
}

} // namespace brepstudio
