#include <vine/graphics/Picker.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/geom/spatial/Aabb.hpp>
#include <vine/geom/spatial/Ray.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Rect2.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/Topology.hpp>

#include "DerivedStreamCache.hpp"
#include "SceneRows.hpp"
#include "SceneWalk.hpp"
#include "TriangleStream.hpp"

VN_GRAPHICS_NS_BEGIN

Picker::Picker(rptr<Camera> camera, rptr<Scene> scene, vn::math::Vec2i pixel_extent, CameraSnapshot presented) noexcept
  : camera_(camera)
  , scene_(scene)
  , pixel_extent_(pixel_extent)
  , presented_(presented)
{}

RayIntersectionResult Picker::pick(double x, double y, std::uint32_t layer_mask) const
{
    if (scene_ == nullptr || pixel_extent_.x <= 0 || pixel_extent_.y <= 0) {
        return RayIntersectionResult{}; // no scene, or no picture: nothing under a pixel that is not on a picture
    }

    // The pixel's SAMPLE is its centre (graphics-navigation.md 2.6), and the division is by the extent the events
    // were stated in - never a second, derived size.
    const vn::math::Vec2d screen01{ (x + 0.5) / static_cast<double>(pixel_extent_.x),
                                    (y + 0.5) / static_cast<double>(pixel_extent_.y) };

    if (presented_.present) {
        const std::optional<vn::geom::spatial::Rayd> ray = presented_.screenRay(screen01);
        if (!ray.has_value()) {
            return RayIntersectionResult{}; // the presented picture holds no usable camera
        }
        return RayIntersection::intersectScene(*ray, scene_, layer_mask);
    }

    if (camera_ == nullptr) {
        return RayIntersectionResult{};
    }
    return RayIntersection::intersectScene(camera_->screenToWorldRay(screen01), scene_, layer_mask);
}


LineIntersectionResult Picker::pickLine(double x, double y, double tolerance_pixels, std::uint32_t layer_mask) const
{
    if (scene_ == nullptr || pixel_extent_.x <= 0 || pixel_extent_.y <= 0 || tolerance_pixels < 0.0) {
        return LineIntersectionResult{};
    }

    const vn::math::Vec2d screen01{ (x + 0.5) / static_cast<double>(pixel_extent_.x),
                                    (y + 0.5) / static_cast<double>(pixel_extent_.y) };
    CameraSnapshot       live_snapshot;
    const CameraSnapshot* picture = nullptr;
    if (presented_.present) {
        picture = &presented_;
    }
    else if (camera_ != nullptr) {
        live_snapshot = CameraSnapshot::of(*camera_);
        picture       = &live_snapshot;
    }
    if (picture == nullptr) {
        return LineIntersectionResult{};
    }
    const std::optional<vn::geom::spatial::Rayd> ray = picture->screenRay(screen01);
    if (!ray.has_value()) {
        return LineIntersectionResult{};
    }

    const double m11 = std::abs(picture->projection.element(1, 1));
    if (!(m11 > 1e-12)) {
        return LineIntersectionResult{};
    }
    LinePickTolerance tolerance;
    if (std::abs(picture->projection.element(3, 2)) <= 1e-12) {
        // Orthographic: one pixel is a fixed world length (the window height divided by the picture height).
        tolerance.constant = (2.0 / m11) / static_cast<double>(pixel_extent_.y) * tolerance_pixels;
    }
    else {
        // Perspective: one pixel subtends 2 / (m11 * height) radians, so the world radius grows with ray distance.
        tolerance.per_distance = (2.0 / (m11 * static_cast<double>(pixel_extent_.y))) * tolerance_pixels;
    }
    return RayIntersection::intersectSceneLine(*ray, scene_, tolerance, layer_mask);
}


namespace
{

using vn::math::Mat4d;
using vn::math::Rect2d;
using vn::math::Vec2d;
using vn::math::Vec3d;

/// Tolerance for inclusive boundary comparisons in normalized device coordinates.
constexpr double kRegionEpsilon = 1.0e-9;

/// One homogeneous clip-space point.
using ClipPoint = std::array<double, 4>;

/**
 * @brief Transforms a local-space point through one affine placement and the picture's projection.
 *
 * @param clip_from_local Projection * view * placement.
 * @param point           Local point.
 * @return Homogeneous clip-space point.
 */
ClipPoint clipPoint(const Mat4d& clip_from_local, const Vec3d& point) noexcept
{
    const double x = point.x;
    const double y = point.y;
    const double z = point.z;
    ClipPoint    out{};
    for (int row = 0; row < 4; ++row) {
        out[static_cast<std::size_t>(row)] = clip_from_local.element(static_cast<std::size_t>(row), 0) * x +
                                              clip_from_local.element(static_cast<std::size_t>(row), 1) * y +
                                              clip_from_local.element(static_cast<std::size_t>(row), 2) * z +
                                              clip_from_local.element(static_cast<std::size_t>(row), 3);
    }
    return out;
}

/// @return Whether every component of @p point is finite.
bool isFinitePoint(const ClipPoint& point) noexcept
{
    return std::isfinite(point[0]) && std::isfinite(point[1]) && std::isfinite(point[2]) && std::isfinite(point[3]);
}

/// @return Whether @p point lies in front of the near plane (z + w >= 0 and w > 0).
bool isInFrontOfNear(const ClipPoint& point) noexcept
{
    return point[3] > 0.0 && point[2] + point[3] >= 0.0;
}

/**
 * @brief Clips a triangle against the near plane z + w >= 0, without allocating.
 *
 * @param input  Triangle clip-space vertices.
 * @param output Receives the clipped polygon (at most four vertices).
 * @param count  Receives the number of vertices written to @p output.
 */
void clipAgainstNearPlane(const std::array<ClipPoint, 3>& input, std::array<ClipPoint, 4>& output,
                          std::size_t& count) noexcept
{
    count = 0u;
    const auto append = [&](const ClipPoint& point) {
        if (count < output.size()) {
            output[count++] = point;
        }
    };
    for (std::size_t index = 0u; index < input.size(); ++index) {
        const ClipPoint& current = input[index];
        const ClipPoint& previous = input[(index + input.size() - 1u) % input.size()];
        const double     d_prev   = previous[2] + previous[3];
        const double     d_cur    = current[2] + current[3];
        const bool       prev_in  = d_prev >= 0.0;
        const bool       cur_in   = d_cur >= 0.0;
        if (prev_in != cur_in) {
            const double denominator = d_prev - d_cur;
            if (std::abs(denominator) > 1.0e-30) {
                const double t = d_prev / denominator;
                ClipPoint    intersection{};
                for (std::size_t component = 0u; component < 4u; ++component) {
                    intersection[component] = previous[component] + t * (current[component] - previous[component]);
                }
                append(intersection);
            }
        }
        if (cur_in) {
            append(current);
        }
    }
}

/// @return Whether @p point lies inside @p rect, boundaries inclusive within the region tolerance.
bool insideRect(const Vec2d& point, const Rect2d& rect) noexcept
{
    return point.x >= rect.xmin - kRegionEpsilon && point.x <= rect.xmax + kRegionEpsilon &&
           point.y >= rect.ymin - kRegionEpsilon && point.y <= rect.ymax + kRegionEpsilon;
}

/// @return 2D cross product (b - a) x (c - a).
double cross(const Vec2d& a, const Vec2d& b, const Vec2d& c) noexcept
{
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

/// @return Whether @p point lies on segment @p a-@p b within the region tolerance.
bool onSegment(const Vec2d& a, const Vec2d& b, const Vec2d& point) noexcept
{
    return point.x >= std::min(a.x, b.x) - kRegionEpsilon && point.x <= std::max(a.x, b.x) + kRegionEpsilon &&
           point.y >= std::min(a.y, b.y) - kRegionEpsilon && point.y <= std::max(a.y, b.y) + kRegionEpsilon;
}

/// @return Whether two closed 2D segments intersect (collinear endpoint contact included).
bool segmentsIntersect(const Vec2d& p1, const Vec2d& p2, const Vec2d& q1, const Vec2d& q2) noexcept
{
    const double o1 = cross(p1, p2, q1);
    const double o2 = cross(p1, p2, q2);
    const double o3 = cross(q1, q2, p1);
    const double o4 = cross(q1, q2, p2);
    if (((o1 > kRegionEpsilon && o2 < -kRegionEpsilon) || (o1 < -kRegionEpsilon && o2 > kRegionEpsilon)) &&
        ((o3 > kRegionEpsilon && o4 < -kRegionEpsilon) || (o3 < -kRegionEpsilon && o4 > kRegionEpsilon))) {
        return true;
    }
    if (std::abs(o1) <= kRegionEpsilon && onSegment(p1, p2, q1)) {
        return true;
    }
    if (std::abs(o2) <= kRegionEpsilon && onSegment(p1, p2, q2)) {
        return true;
    }
    if (std::abs(o3) <= kRegionEpsilon && onSegment(q1, q2, p1)) {
        return true;
    }
    if (std::abs(o4) <= kRegionEpsilon && onSegment(q1, q2, p2)) {
        return true;
    }
    return false;
}

/// @return Whether @p point lies in or on a convex polygon (false for a degenerate polygon).
bool insideConvexPolygon(const Vec2d& point, const std::span<const Vec2d> polygon) noexcept
{
    if (polygon.size() < 3u) {
        return false;
    }
    double sign = 0.0;
    for (std::size_t index = 0u; index < polygon.size(); ++index) {
        const double value = cross(polygon[index], polygon[(index + 1u) % polygon.size()], point);
        if (std::abs(value) <= kRegionEpsilon) {
            continue;
        }
        if (sign == 0.0) {
            sign = value;
        }
        else if ((sign > 0.0) != (value > 0.0)) {
            return false;
        }
    }
    return sign != 0.0;
}

/// @return Whether a projected convex polygon touches or overlaps @p rect (boundaries inclusive).
bool polygonIntersectsRect(const std::span<const Vec2d> polygon, const Rect2d& rect) noexcept
{
    if (polygon.empty()) {
        return false;
    }
    for (const Vec2d& point : polygon) {
        if (insideRect(point, rect)) {
            return true;
        }
    }
    const std::array<Vec2d, 4> corners{
        Vec2d{ rect.xmin, rect.ymin },
        Vec2d{ rect.xmax, rect.ymin },
        Vec2d{ rect.xmax, rect.ymax },
        Vec2d{ rect.xmin, rect.ymax },
    };
    for (const Vec2d& corner : corners) {
        if (insideConvexPolygon(corner, polygon)) {
            return true;
        }
    }
    const std::size_t edge_count = polygon.size() >= 2u ? polygon.size() : 0u;
    for (std::size_t edge = 0u; edge < edge_count; ++edge) {
        const Vec2d& a = polygon[edge];
        const Vec2d& b = polygon[(edge + 1u) % polygon.size()];
        for (std::size_t side = 0u; side < corners.size(); ++side) {
            if (segmentsIntersect(a, b, corners[side], corners[(side + 1u) % corners.size()])) {
                return true;
            }
        }
    }
    return false;
}

/**
 * @brief Conservative screen-space reject of a world-space box through the picture's projection.
 *
 * @details
 * - A box that crosses or lies behind the near plane is never pruned: its projected silhouette is unbounded there.
 *   A box wholly in front is projected through its eight corners; if their NDC bounds miss @p ndc_rect the whole box
 *   misses the region and the caller may skip its triangles.
 *
 * @param world_box World-space box of the subtree.
 * @param view_projection Projection * view of the picture.
 * @param ndc_rect  Normalized clip-space rectangle to test.
 * @return true when the box is unknown, crosses the near plane, or may overlap @p ndc_rect.
 */
bool worldBoxMayHitRegion(const vn::geom::spatial::Aabbd& world_box, const Mat4d& view_projection, const Rect2d& ndc_rect)
{
    if (!world_box.isValid()) {
        return true;
    }
    const auto minimum = world_box.min();
    const auto maximum = world_box.max();
    double     min_x   = std::numeric_limits<double>::infinity();
    double     min_y   = std::numeric_limits<double>::infinity();
    double     max_x   = -std::numeric_limits<double>::infinity();
    double     max_y   = -std::numeric_limits<double>::infinity();
    for (const double x : { minimum.x, maximum.x }) {
        for (const double y : { minimum.y, maximum.y }) {
            for (const double z : { minimum.z, maximum.z }) {
                const ClipPoint clip = clipPoint(view_projection, Vec3d(x, y, z));
                if (!isFinitePoint(clip) || !isInFrontOfNear(clip)) {
                    return true;
                }
                const double ndc_x = clip[0] / clip[3];
                const double ndc_y = clip[1] / clip[3];
                min_x              = std::min(min_x, ndc_x);
                min_y              = std::min(min_y, ndc_y);
                max_x              = std::max(max_x, ndc_x);
                max_y              = std::max(max_y, ndc_y);
            }
        }
    }
    return !(max_x < ndc_rect.xmin - kRegionEpsilon || min_x > ndc_rect.xmax + kRegionEpsilon ||
             max_y < ndc_rect.ymin - kRegionEpsilon || min_y > ndc_rect.ymax + kRegionEpsilon);
}

} // namespace

std::vector<RegionGeometryResult> Picker::pickRegion(const vn::math::Rect2d& rect, const std::uint32_t layer_mask) const
{
    std::vector<RegionGeometryResult> results;
    if (scene_ == nullptr || pixel_extent_.x <= 0 || pixel_extent_.y <= 0 || !rect.isFinite() || rect.isNeg()) {
        return results;
    }

    CameraSnapshot picture = presented_;
    if (!picture.present) {
        if (camera_ == nullptr) {
            return results;
        }
        picture = CameraSnapshot::of(*camera_);
    }
    if (!picture.present) {
        return results;
    }

    const double width  = static_cast<double>(pixel_extent_.x);
    const double height = static_cast<double>(pixel_extent_.y);
    const double left   = 2.0 * ((rect.xmin + 0.5) / width) - 1.0;
    const double right  = 2.0 * ((rect.xmax + 0.5) / width) - 1.0;
    const double bottom = 1.0 - 2.0 * ((rect.ymax + 0.5) / height);
    const double top    = 1.0 - 2.0 * ((rect.ymin + 0.5) / height);
    const Rect2d  ndc_rect{ left, bottom, right, top };
    const Mat4d   view_projection = picture.projection * picture.view;

    if (!scene_->isVisible()) {
        return results;
    }

    const detail::SceneBake&    rows  = detail::SceneRows::liveRows(*scene_);
    detail::DerivedStreamCache& cache = detail::SceneRows::derivedCache(*scene_);
    detail::walkPickableRows(
      rows, layer_mask,
      [&](const vn::geom::spatial::Aabbd& world_box) {
          return worldBoxMayHitRegion(world_box, view_projection, ndc_rect);
      },
      [&](const vn::sptr<vn::graphics::Geometry>& geometry, const Mat4d& world) {
          if (geometry == nullptr) {
              return;
          }
          const vn::geom::spatial::Aabbd local_box = detail::derivedGeometrySubtreeBounds(*geometry, cache);
          if (local_box.isValid()) {
              const vn::geom::spatial::Aabbd world_box = local_box.transformed(world);
              if (world_box.isValid() && !worldBoxMayHitRegion(world_box, view_projection, ndc_rect)) {
                  return;
              }
          }
          RegionGeometryResult geometry_result;
          geometry_result.geometry = geometry;
          bool has_triangle         = false;
          bool all_contained        = true;

          const auto evaluate_triangle = [&](const Mat4d& placement, const std::uint32_t instance_index,
                                             const std::uint32_t primitive_index, const std::size_t triangle_index,
                                             const vn::math::Vec3f& a, const vn::math::Vec3f& b,
                                             const vn::math::Vec3f& c) {
              const Mat4d clip_from_local = view_projection * placement;
              const std::array<ClipPoint, 3> clip{
                  clipPoint(clip_from_local, Vec3d(a.x, a.y, a.z)),
                  clipPoint(clip_from_local, Vec3d(b.x, b.y, b.z)),
                  clipPoint(clip_from_local, Vec3d(c.x, c.y, c.z)),
              };
              if (!isFinitePoint(clip[0]) || !isFinitePoint(clip[1]) || !isFinitePoint(clip[2])) {
                  return;
              }
              has_triangle = true;

              bool contained = true;
              for (const ClipPoint& point : clip) {
                  if (!isInFrontOfNear(point)) {
                      contained = false;
                      continue;
                  }
                  if (!insideRect(Vec2d{ point[0] / point[3], point[1] / point[3] }, ndc_rect)) {
                      contained = false;
                  }
              }
              all_contained = all_contained && contained;

              std::array<ClipPoint, 4> clipped{};
              std::size_t              clipped_count = 0u;
              if (isInFrontOfNear(clip[0]) && isInFrontOfNear(clip[1]) && isInFrontOfNear(clip[2])) {
                  clipped[0]    = clip[0];
                  clipped[1]    = clip[1];
                  clipped[2]    = clip[2];
                  clipped_count = 3u;
              }
              else {
                  clipAgainstNearPlane(clip, clipped, clipped_count);
              }
              if (clipped_count == 0u) {
                  return;
              }
              std::array<Vec2d, 4> polygon{};
              for (std::size_t vertex = 0u; vertex < clipped_count; ++vertex) {
                  const ClipPoint& point = clipped[vertex];
                  if (!isFinitePoint(point) || point[3] <= 0.0) {
                      return;
                  }
                  polygon[vertex] = Vec2d{ point[0] / point[3], point[1] / point[3] };
              }
              if (!contained &&
                  !polygonIntersectsRect(std::span<const Vec2d>(polygon.data(), clipped_count), ndc_rect)) {
                  return;
              }
              geometry_result.triangles.push_back(RegionTriangleResult{
                primitive_index,
                instance_index,
                triangle_index,
                contained,
              });
          };

          for (std::size_t primitive_index = 0u; primitive_index < geometry->primitiveCount(); ++primitive_index) {
              const vn::graphics::Primitive* primitive = geometry->primitive(primitive_index);
              if (primitive == nullptr || !vn::graphics::isTriangleTopology(primitive->topology)) {
                  continue;
              }
              DrawTriangleStream view(*geometry, primitive_index);
              if (!view.valid()) {
                  continue;
              }
              const TriangleStream&           stream         = view.stream();
              const std::size_t               triangle_count = stream.triangleCount();
              const std::span<const vn::math::Vec3f> positions = stream.positions();
              const auto                      visit           = [&](const Mat4d& placement,
                                                                     const std::uint32_t instance_index) {
                  for (std::size_t triangle_index = 0u; triangle_index < triangle_count; ++triangle_index) {
                      const std::optional<std::array<std::uint32_t, 3>> corners = stream.triangleAt(triangle_index);
                      if (!corners.has_value()) {
                          continue;
                      }
                      if ((*corners)[0] >= positions.size() || (*corners)[1] >= positions.size() ||
                          (*corners)[2] >= positions.size()) {
                          continue;
                      }
                      evaluate_triangle(placement, instance_index, static_cast<std::uint32_t>(primitive_index),
                                        triangle_index, positions[(*corners)[0]], positions[(*corners)[1]],
                                        positions[(*corners)[2]]);
                  }
              };
              if (!primitive->hasInstances()) {
                  visit(world, std::numeric_limits<std::uint32_t>::max());
                  continue;
              }
              const std::size_t instance_count = primitive->instanceCount();
              for (std::size_t instance = 0u; instance < instance_count; ++instance) {
                  const std::optional<Mat4d> matrix = primitive->instanceMatrix(instance);
                  if (!matrix.has_value()) {
                      continue;
                  }
                  visit(world * *matrix, static_cast<std::uint32_t>(instance));
              }
          }

          if (!geometry_result.triangles.empty()) {
              geometry_result.fullyContained = has_triangle && all_contained;
              results.push_back(std::move(geometry_result));
          }
      });

    return results;
}

VN_GRAPHICS_NS_END
