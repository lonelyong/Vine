#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include <vine/math/Vector3.hpp>

/**
 * @brief The geometry and addressing primitives the kit's operation translation units share.
 *
 * @details
 * - This header is the kit's implementation, not its vocabulary: it is not installed, it carries no stability
 *   promise, and no public header includes it. The kit sources and the algorithm contract tests are its only
 *   consumers.
 * - Progress and cancellation live beside it in `OperationProgress.hpp`; a translation unit includes only the
 *   header whose facts it uses. A helper used by a single translation unit stays there (`G8`).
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
 * @brief Maps a float to its exact bit pattern, normalizing both zeroes to one key.
 *
 * @param value Float to encode.
 * @return The bit pattern with `-0.0f` folded into `+0.0f`.
 */
inline std::uint32_t floatBits(const float value) noexcept
{
    const float normalized = value == 0.0f ? 0.0f : value;
    std::uint32_t bits     = 0;
    std::memcpy(&bits, &normalized, sizeof bits);
    return bits;
}

/**
 * @brief A vertex position's exact float bits, the geometric identity of a vertex in split/per-corner meshes.
 *
 * @details
 * - The loader deliberately keeps per-face corners (`MeshLoader.cpp`), so two vertices that meet at one geometric
 *   point can have different indices. Topology built for normals and boundary detection keys by this value instead of
 *   by vertex index, which makes those algorithms behave the same on indexed and per-corner meshes.
 */
struct PositionKey {
    std::uint32_t x{ 0 };
    std::uint32_t y{ 0 };
    std::uint32_t z{ 0 };

    friend bool operator==(const PositionKey&, const PositionKey&) = default;
    friend auto operator<=>(const PositionKey&, const PositionKey&) = default;
};

/**
 * @brief Builds the geometric identity of @p position.
 *
 * @param position Position to encode.
 * @return Its exact bit key.
 */
inline PositionKey positionKey(const vn::math::Vec3f& position) noexcept
{
    return PositionKey{ floatBits(position.x), floatBits(position.y), floatBits(position.z) };
}

/// One undirected geometric edge: the two endpoint position keys in ascending order.
struct EdgeKey {
    PositionKey first{};
    PositionKey second{};

    friend bool operator==(const EdgeKey&, const EdgeKey&) = default;
};

/**
 * @brief Orders two position keys into one undirected edge key.
 *
 * @param first  One endpoint.
 * @param second The other endpoint.
 * @return The edge key with the smaller position first.
 */
inline EdgeKey edgeKey(const PositionKey& first, const PositionKey& second)
{
    if (second < first) {
        return EdgeKey{ second, first };
    }
    return EdgeKey{ first, second };
}

struct PositionKeyHash {
    std::size_t operator()(const PositionKey& key) const noexcept
    {
        std::size_t hash = 1469598103934665603ull;
        hash ^= key.x;
        hash *= 1099511628211ull;
        hash ^= key.y;
        hash *= 1099511628211ull;
        hash ^= key.z;
        hash *= 1099511628211ull;
        return hash;
    }
};

struct EdgeKeyHash {
    std::size_t operator()(const EdgeKey& key) const noexcept
    {
        const PositionKeyHash hash_position;
        std::size_t             hash = hash_position(key.first);
        hash ^= hash_position(key.second) + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
        return hash;
    }
};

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
