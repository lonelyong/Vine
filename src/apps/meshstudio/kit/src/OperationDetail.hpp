#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <vine/math/Vector3.hpp>
#include <vine/models/Mesh.hpp>

/**
 * @brief The primitives the operation translation units share.
 *
 * @details
 * - This header is the kit's implementation, not its vocabulary: it is not installed, it carries no stability
 *   promise, and no public header includes it. The kit sources and the algorithm contract tests are its only
 *   consumers.
 * - The two groups are the ones more than one operation needs - a triangle's corner triple and the double
 *   precision arithmetic that authors normals - plus the "no index" sentinel of the entry/node remap tables.
 *   A helper used by a single translation unit stays there (`G8`).
 */
namespace meshstudio::kit::detail
{


/// The coarsest clustering grid; fewer cells collapse a whole model to a handful of triangles.
inline constexpr std::size_t kMinClusterResolution = 2u;

/// The finest clustering grid this implementation searches; a candidate above it is clamped into the legal window.
inline constexpr std::size_t kMaxClusterResolution = 4096u;

/**
 * @brief The three grid resolutions the clustering search measures for @p target triangles.
 *
 * @details
 * - The surface estimate `ceil(sqrt(target))` is clamped into `[kMinClusterResolution, kMaxClusterResolution]`
 *   before the neighbours are formed, so a target above the cap's capacity still yields legal candidates instead
 *   of skipping every measurement and falling back to the coarsest grid.
 *
 * @param target Desired triangle count.
 * @return Lower, estimated and upper candidate resolutions, in that order.
 */
inline std::array<std::size_t, 3> clusterResolutionCandidates(const std::size_t target)
{
    const auto estimate = std::clamp(static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(target)))),
                                     kMinClusterResolution, kMaxClusterResolution);
    const auto lower = estimate > kMinClusterResolution ? estimate - 1u : kMinClusterResolution;
    const auto upper = estimate < kMaxClusterResolution ? estimate + 1u : kMaxClusterResolution;
    return { lower, estimate, upper };
}

/// One triangle's three corner indices into a mesh's vertex arrays.
using Corners = std::array<std::uint32_t, 3>;

/// "No index" sentinel for the remap tables and the node/entry references.
constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;

/**
 * @brief Widens a float position into the double accumulator the geometry math uses.
 *
 * @param value The float position.
 * @return The same position in double precision.
 */
inline vn::math::Vec3d widen(const vn::math::Vec3f& value)
{
    return vn::math::Vec3d(value.x, value.y, value.z);
}

/**
 * @brief Narrows an accumulated vector back to the mesh's float storage.
 *
 * @param value The accumulated vector.
 * @return The same vector in float precision.
 */
inline vn::math::Vec3f narrow(const vn::math::Vec3d& value)
{
    return vn::math::Vec3f(static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z));
}

/**
 * @brief The area vector of one triangle: its unnormalised normal, whose length is twice the triangle's area.
 *
 * @param mesh    The mesh the corners index into.
 * @param corners The three corner indices of one triangle.
 * @return The area vector in double precision.
 */
inline vn::math::Vec3d areaVector(const vn::models::Mesh& mesh, const Corners& corners)
{
    const auto            positions = mesh.positions();
    const vn::math::Vec3d a         = widen(positions[corners[0]]);
    const vn::math::Vec3d b         = widen(positions[corners[1]]);
    const vn::math::Vec3d c         = widen(positions[corners[2]]);
    return (b - a).cross(c - a);
}

/**
 * @brief A unit normal from the summed area vectors of the faces around one vertex.
 *
 * @details
 * - A vertex no face reaches (an unused vertex, or a mesh of degenerate faces only) still needs a direction the
 *   renderer can use; +Z is that fixed answer, and it is stated here rather than left as a zero vector.
 *
 * @param accumulated Sum of the surrounding faces' area vectors.
 * @return The unit normal, or +Z when the sum has no direction.
 */
inline vn::math::Vec3f unitNormal(const vn::math::Vec3d& accumulated)
{
    const double length2 = accumulated.length2();
    if (!(length2 > 0.0)) {
        return vn::math::Vec3f(0.0f, 0.0f, 1.0f);
    }
    return narrow(accumulated / std::sqrt(length2));
}

} // namespace meshstudio::kit::detail
