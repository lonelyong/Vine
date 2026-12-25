#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <limits>
#include <vector>

#include <vine/geom/spatial/Ray.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/Ptr.hpp>

// The result OWNS a Geometry, and sptr finds add_ref/release by ADL on the complete type - a forward
// declaration here compiles until a consumer instantiates the result's special members without Geometry.hpp.
#include "Geometry.hpp"
#include "Node.hpp"

VN_GRAPHICS_NS_BEGIN

using vn::math::Mat4d;
using vn::math::Vec2d;
using vn::math::Vec3d;

class Scene;

/**
 * @brief Result of ray-geometry intersection test.
 *
 * @details
 * - Everything a consumer needs from one hit: whether it happened, where (point / normal / distance),
 *   which geometry, and which triangle (max() when not applicable).
 */
struct VN_GRAPHICS_API RayIntersectionResult {
    /** Whether the ray hit the geometry. */
    bool hit = false;

    /** Intersection point position (world space). */
    Vec3d point;

    /** Surface normal at intersection point. */
    Vec3d normal;

    /** Distance from ray origin to intersection point. */
    double distance = std::numeric_limits<double>::max();

    /** The geometry whose data was intersected (the mesh, shared by every instance). */
    sptr<Geometry> geometry;

    /** Which instance of the hit primitive was intersected; max() for a primitive without a stream. */
    std::uint32_t instanceIndex = std::numeric_limits<std::uint32_t>::max();

    /** Triangle index (if applicable, otherwise max). */
    std::size_t triangleIndex = std::numeric_limits<std::size_t>::max();

    /** Which of the geometry's primitives was hit (see Geometry::primitive). A geometry is picked through its
     *  TRIANGLE primitives only - a line or point primitive is not a surface - so this names the part that
     *  was actually intersected. */
    std::uint32_t primitiveIndex = 0;
};

/**
 * @brief Screen-space-picked world tolerance for a generic line/segment query.
 *
 * @details
 * - The world radius within which a segment is still "under" the pointer is `constant + per_distance * t`, where `t`
 *   is the distance along the ray to the closest ray point. A perspective picture has `per_distance > 0` (one pixel
 *   subtends a fixed angle, so the world tolerance grows with depth); an orthographic picture has `constant > 0`
 *   (one pixel has a fixed world size). `Picker::pickLine()` builds this value from the picture and its pixel extent,
 *   so the geometry query never reads a camera or a viewport itself.
 */
struct LinePickTolerance {
    /// World radius per unit ray distance; non-zero for a perspective picture.
    double per_distance{ 0.0 };
    /// Constant world radius; non-zero for an orthographic picture.
    double constant{ 0.0 };

    /**
     * @brief Returns the world radius allowed at ray distance @p distance.
     *
     * @param distance Distance along the ray, in world units.
     * @return Allowed world radius at that distance.
     */
    double radiusAt(double distance) const noexcept
    {
        return constant + per_distance * (distance > 0.0 ? distance : 0.0);
    }
};

/**
 * @brief Result of a generic line/segment ray query.
 *
 * @details
 * - A line query has its own answer: it carries the geometry, primitive and segment ordinal together with the nearest
 *   point on the segment and the ray distance used to choose it. It is never folded into
 *   `RayIntersectionResult::triangleIndex`, because a segment is not a triangle and a caller that needs a triangle hit
 *   must not receive one from a line primitive.
 */
struct VN_GRAPHICS_API LineIntersectionResult {
    /// Whether a segment was hit within the tolerance.
    bool hit = false;
    /// Nearest point on the hit segment, in world space.
    Vec3d point;
    /// Distance from the ray origin to the closest ray point (the depth used to choose the nearest hit).
    double distance = std::numeric_limits<double>::max();
    /// The geometry whose line primitive was hit.
    sptr<Geometry> geometry;
    /// Which instance of the hit primitive was intersected; max() for a primitive without a stream.
    std::uint32_t instanceIndex = std::numeric_limits<std::uint32_t>::max();
    /// Which primitive of @ref geometry was hit.
    std::uint32_t primitiveIndex = 0;
    /// Segment ordinal inside the hit primitive (pair ordinal for `Topology::Lines`, segment ordinal for `LineStrip`).
    std::size_t segmentIndex = std::numeric_limits<std::size_t>::max();
};

/**
 * @brief Ray-geometry intersection computation.
 *
 * @details
 * - Static queries against one geometry or a whole scene, in world space.
 * - WHAT A SCENE QUERY READS is the CONTENT, and it says so once here instead of leaving a caller to infer it:
 *   - visibility: a node whose `isVisible()` is false is skipped, and so is a scene whose own `isVisible()` is
 *     false - the same gate the collection applies, so the pick and the picture agree about what exists;
 *   - layers: the query's mask selects exactly like the collection (see Scene::collectDrawItems);
 *   - the DATA's topology: only TRIANGLE primitives are surfaces, so a line or point primitive is not a hit and
 *     there is no pixel tolerance (a pick selects surfaces, not edges - see Primitive.hpp);
 *   - the node's own placement (`worldMatrix`): a billboard's per-view rotation is a fact of the VIEW, not of the
 *     content, so a pick selects a billboard where its node stands, not where one camera happened to turn it (see
 *     AutoTransform).
 * - WHAT IT DOES NOT READ are the pass' viewing switches: clip planes, cull mode, a polygon or topology override.
 *   Those decide HOW a frame shows the content, and a selection is a statement about the content; a host that wants
 *   the picture's own filter asks the query with the ray it already filtered.
 */
class VN_GRAPHICS_API RayIntersection {
  public:
    /** @brief Ray query mode controlling how many hits are collected. */
    enum class Mode : std::uint8_t
    {
        Nearest, // Only the closest intersection per geometry (fastest).
        AllHits, // Every triangle intersection, sorted near to far.
    };

    /** @brief Tests ray intersection with a single geometry (closest hit only).
     *
     * @details
     * - A geometry whose @p world is SINGULAR (a zero scale on any axis, so the transform loses a
     *   dimension) has no volume to intersect: it is reported as a miss rather than tested in a space it
     *   does not have.
     *
     * @param ray      The ray to test.
     * @param geometry The geometry to intersect with (the result shares ownership of it).
     * @param world    World transform of the geometry (must be invertible to be picked).
     * @return Intersection result; hit=false when there is no intersection.
     */
    static RayIntersectionResult intersect(const vn::geom::spatial::Rayd& ray, const sptr<Geometry>& geometry, const Mat4d& world);

    /** @brief Tests ray intersection with a single geometry for a given mode.
     *
     * @details
     * - Nearest returns at most the closest hit; AllHits returns every triangle hit of the geometry
     *   (front and back faces), each tagged with the geometry, in no particular order - sort by distance
     *   when ordering is needed.
     *
     * @param ray      The ray to test.
     * @param geometry The geometry to intersect with (the results share ownership of it).
     * @param world    World transform of the geometry.
     * @param mode     Query mode.
     * @return Vector of intersection results (may be empty).
     */
    static std::vector<RayIntersectionResult> intersect(const vn::geom::spatial::Rayd& ray, const sptr<Geometry>& geometry, const Mat4d& world, Mode mode);

    /** @brief Tests ray intersection with all geometries in a scene (closest hit only).
     *
     * @details
     * - The @p layer_mask selects like the collection does (see Scene::collectDrawItems): a visible
     *   geometry whose resolved layers do not intersect the mask is left out of the query; a node that
     *   re-declares its layers is picked under its own declaration (containers are structure - the test is
     *   taken at the drawn geometry); kAllLayers (the default) picks everything visible, exactly as before.
     *
     * @param ray        The ray to test.
     * @param scene      The scene containing geometries.
     * @param layer_mask Layers this query picks (see Node::setLayers).
     * @return Intersection result; hit=false when there is no intersection.
     */
    static RayIntersectionResult intersectScene(const vn::geom::spatial::Rayd& ray, rptr<Scene> scene, std::uint32_t layer_mask = kAllLayers);

    /** @brief Tests ray intersection with all geometries in a scene, for a given mode.
     *
     * @details
     * - Results are sorted by distance (near to far). Nearest returns the closest hit of every geometry;
     *   AllHits returns every triangle hit in the scene, including one entry per instance.
     * - The @p layer_mask selects like the collection does (see Scene::collectDrawItems): a visible
     *   geometry whose resolved layers do not intersect the mask is left out; a re-declaration counts;
     *   kAllLayers (the default) picks everything visible.
     *
     * @param ray        The ray to test.
     * @param scene      The scene containing geometries.
     * @param mode       Query mode; defaults to AllHits.
     * @param layer_mask Layers this query picks (see Node::setLayers).
     * @return Vector of intersection results (may be empty).
     */
    static std::vector<RayIntersectionResult>
    intersectSceneAll(const vn::geom::spatial::Rayd& ray, rptr<Scene> scene, Mode mode = Mode::AllHits, std::uint32_t layer_mask = kAllLayers);

    /**
     * @brief Tests a ray against one geometry's line primitives within a world-space tolerance.
     *
     * @details
     * - Only `Topology::Lines` and `Topology::LineStrip` primitives are walked. A line-list primitive pairs consecutive
     *   corners (segment `2i`, `2i+1`); a line-strip primitive forms one segment per consecutive pair. The primitive's
     *   index slice and instances are honoured exactly as the triangle query honours them.
     * - The nearest hit is the one whose closest ray point is nearest the ray origin; segments outside
     *   `tolerance.radiusAt(t)` are not hits.
     *
     * @param ray       The ray to test.
     * @param geometry  Geometry to query (the result shares ownership of it).
     * @param world     World transform of the geometry; singular transforms report a miss.
     * @param tolerance Screen-derived world tolerance at the nearest ray point.
     * @return The nearest line hit, or a result whose `hit` is false.
     */
    static LineIntersectionResult intersectLine(const vn::geom::spatial::Rayd& ray,
                                                const sptr<Geometry>&         geometry,
                                                const Mat4d&                  world,
                                                const LinePickTolerance&      tolerance);

    /**
     * @brief Tests a ray against the line primitives of every visible geometry in a scene.
     *
     * @details
     * - Visibility, opacity, layers, transforms and instances obey the same rules as `intersectScene`; only line
     *   primitives participate, so a triangle geometry is not a line hit and vice versa.
     *
     * @param ray        The ray to test.
     * @param scene      Scene to query.
     * @param tolerance  Screen-derived world tolerance.
     * @param layer_mask Layers this query picks.
     * @return The nearest line hit in the scene, or a miss.
     */
    static LineIntersectionResult intersectSceneLine(const vn::geom::spatial::Rayd& ray,
                                                     rptr<Scene>                   scene,
                                                     const LinePickTolerance&      tolerance,
                                                     std::uint32_t                 layer_mask = kAllLayers);
};

VN_GRAPHICS_NS_END
