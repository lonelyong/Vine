#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include <meshstudio/kit/Operation.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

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

/// The one cancellation diagnostic every in-place operation reports (see ADR-2026-12-05 D14).
inline constexpr const char8_t kCancelledMessage[] = u8"the operation was cancelled";

/// Work units between progress reports inside a tight loop; keeps reporting overhead off the per-item path.
constexpr std::size_t kProgressBatch = 16384u;

/**
 * @brief One operation's progress scale plus batched reporting and cancellation polling.
 *
 * @details
 * - A tick is cheap (one counter update plus an atomic cancellation read); the scope is advanced only once per
 *   batch, so a million-triangle loop does not construct a ProgressRange per element while the bar still moves.
 * - `total_work` is the estimated unit count; a caller that over- or under-estimates still gets monotonic progress
 *   because ProgressScope clamps the scale.
 */
class WorkMeter {
  public:
    WorkMeter(vn::progress::ProgressRange progress, const std::size_t total_work)
      : scope_(std::move(progress), {}, total_work > 0u ? static_cast<double>(total_work) : 1.0)
    {}

    bool isCancelled() const
    {
        return scope_.isCancelled();
    }

    /**
     * @brief Accounts for @p units of work and returns false once a stop was requested.
     *
     * @param units Work units completed; defaults to one loop element.
     */
    bool tick(const std::size_t units = 1u)
    {
        if (!scope_.isActive()) {
            return true;
        }
        pending_ += units;
        if (pending_ >= kProgressBatch) {
            scope_.next(static_cast<double>(pending_));
            pending_ = 0u;
        }
        return !scope_.isCancelled();
    }

    /// Reports the remaining units and returns false when the final report requested a stop.
    bool finish()
    {
        if (!scope_.isActive()) {
            return true;
        }
        if (pending_ > 0u) {
            scope_.next(static_cast<double>(pending_));
            pending_ = 0u;
        }
        return !scope_.isCancelled();
    }

  private:
    vn::progress::ProgressScope scope_;
    std::size_t                pending_{ 0u };
};

/// @return The shared `OperationResult` for a cancelled run: ok, unchanged, one diagnostic.
inline OperationResult cancelledResult()
{
    OperationResult result;
    result.ok      = true;
    result.changed = false;
    result.message = vn::String(kCancelledMessage);
    return result;
}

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
 * @param positions The mesh's positions the corners index into.
 * @param corners   The three corner indices of one triangle.
 * @return The area vector in double precision.
 */
inline vn::math::Vec3d areaVector(const std::span<const vn::math::Vec3f> positions, const Corners& corners)
{
    const vn::math::Vec3d a = widen(positions[corners[0]]);
    const vn::math::Vec3d b = widen(positions[corners[1]]);
    const vn::math::Vec3d c = widen(positions[corners[2]]);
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
