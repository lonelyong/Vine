#pragma once
#include "graphics_global.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include <vine/math/Rect2.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/Ptr.hpp>

#include "CameraSnapshot.hpp"
#include "RayIntersection.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class Scene;

/**
 * @brief One triangle fact reported by Picker::pickRegion().
 *
 * @details
 * - The identity fields are the same ones RayIntersectionResult reports: the geometry leaf is carried by the
 *   enclosing RegionGeometryResult, `primitiveIndex`/`instanceIndex` name the drawn primitive/instance, and
 *   `triangleIndex` is the ordinal inside that primitive's triangle stream.
 * - `contained` is true only when every original vertex of the triangle is in front of the near plane and projects
 *   inside the rectangle; a triangle crossing the near plane or touching the rectangle from outside is a crossing
 *   hit only.
 */
struct VN_GRAPHICS_API RegionTriangleResult {
    /// Which triangle primitive of the geometry leaf produced the hit.
    std::uint32_t primitiveIndex{ 0 };
    /// Which active instance of that primitive produced the hit; max() for a primitive without instances.
    std::uint32_t instanceIndex{ std::numeric_limits<std::uint32_t>::max() };
    /// Triangle ordinal inside the primitive's triangle stream.
    std::size_t triangleIndex{ std::numeric_limits<std::size_t>::max() };
    /// True when the whole original triangle is in front of the near plane and inside the rectangle.
    bool contained{ false };
};

/**
 * @brief The triangles of one visible geometry leaf that intersect a screen rectangle.
 *
 * @details
 * - A leaf appears only when at least one of its drawn triangles intersects the rectangle.
 * - `fullyContained` is true only when the leaf has at least one drawn triangle and every drawn triangle across its
 *   triangle primitives and active instances is `contained`.
 * - The result shares ownership of the geometry like RayIntersectionResult, because the picker borrows the scene
 *   and a caller resolves the hit through its own tables after the scene may be replaced.
 */
struct VN_GRAPHICS_API RegionGeometryResult {
    /// Hit geometry leaf (shared ownership, matching RayIntersectionResult::geometry).
    sptr<Geometry> geometry;
    /// True only when every drawn triangle of this leaf is contained in the rectangle.
    bool fullyContained{ false };
    /// The intersecting triangle hits, in deterministic primitive/instance/triangle order.
    std::vector<RegionTriangleResult> triangles;
};

/**
 * @brief Answers one question - what element of the scene is under this pixel - as a value built from live facts.
 *
 * @details
 * - FOUR FACTS, NO STORED STATE (`G1` `G10`): the camera to aim with, the scene to query, the pixel extent the
 *   pointer's coordinates are expressed in, and the picture the user is looking at when it is not the live camera
 *   (see CameraSnapshot). Nothing here is cached, so there is no copy to keep in step with a camera that moved or a
 *   scene that was rebuilt: a caller builds one per question (`ToolContext::picker()` answers one per call).
 * - THE PIXEL IS THE EVENT'S OWN (`graphics-navigation.md` §2.6): the position is a pixel index whose sample is its
 *   centre, so the conversion samples `x + 0.5` over the extent. The extent must be the one the EVENTS were stated
 *   in - the same number a manipulator is given by `CameraManipulator::onResize` - which is what keeps the pick and
 *   the camera on one unit (P1 of the interaction design).
 * - THE PRESENTED PICTURE WINS (`graphics-scene.md` §3.5, `graphics-threading.md` N17): when the value carries a
 *   snapshot, the ray is built from it; otherwise from the live camera. A pick aimed with a camera one frame ahead
 *   of the picture selects what the previous picture showed, which at a low frame rate is the wrong element.
 * - THE HIT IS THE EXISTING ANSWER: `RayIntersectionResult`, triangle index included, because a pick is one ray and
 *   one answer rather than a query language.
 *
 * @note
 * - A PICK IS NOT A SELECTION: which element a hit means and what the selection then is belongs to the caller
 *   (`graphics-scene.md` §2.6), and the layer mask is a parameter because the caller knows what it must not pick
 *   (its own highlight overlay) - the framework adds no bits.
 * - A DEAD INPUT ANSWERS A MISS, never an assertion: a null camera, a null scene or an extent with a non-positive
 *   side has nothing to ask, so `hit` stays false.
 */
class VN_GRAPHICS_API Picker {
  public:
    /**
     * @brief Builds a picker from the facts it reads (all borrowed, no copy of any of them beyond the snapshot).
     *
     * @param camera          Camera the ray is built from when no presented picture is given (borrowed).
     * @param scene           Scene the ray is tested against (borrowed).
     * @param pixel_extent    Extent the pointer's coordinates are expressed in; a non-positive side makes every
     *                        pick a miss.
     * @param presented       The picture the user sees, when it is not the live camera; empty to use @p camera.
     */
    Picker(rptr<Camera> camera, rptr<Scene> scene, vn::math::Vec2i pixel_extent, CameraSnapshot presented = {}) noexcept;

  public:
    /**
     * @brief Tests what the picture under pixel (@p x, @p y) shows, as one scene ray query.
     *
     * @details
     * - The position is sampled at its centre (`x + 0.5`) and divided by the extent, in the unit the events (and
     *   the extent) are stated in.
     * - The presented snapshot is used when the value carries one; otherwise the live camera builds the ray.
     * - Only triangle primitives are surfaces (a pick selects surfaces, not edges - see Primitive), and a node that
     *   is not visible is not under the cursor either, exactly as the collection reads it.
     *
     * @param x          Pixel index on the picture's x axis, in the extent's unit.
     * @param y          Pixel index on the picture's y axis, in the extent's unit.
     * @param layer_mask Layers this query picks; #kAllLayers picks everything visible (the caller's mask is used
     *                   verbatim, with no framework bits added).
     * @return The nearest hit of that ray, or a result whose `hit` is false when nothing is there.
     */
    RayIntersectionResult pick(double x, double y, std::uint32_t layer_mask = kAllLayers) const;

    /**
     * @brief Tests which line or segment under pixel (@p x, @p y) lies within a screen-space tolerance.
     *
     * @details
     * - Builds the same ray as `pick()` (the presented picture wins over the live camera) and converts
     *   @p tolerance_pixels to the world tolerance at the closest ray point: an angular tolerance for a perspective
     *   picture and a constant world size for an orthographic one. The line query itself is generic
     *   (`RayIntersection::intersectSceneLine`); this method owns only the camera-to-world conversion.
     * - Visibility, layers, opacity, transforms and instances obey the same rules as `pick()`; only line primitives
     *   participate. The answer is a `LineIntersectionResult` carrying its own segment ordinal, never a triangle hit.
     *
     * @param x                Pixel index on the picture's x axis.
     * @param y                Pixel index on the picture's y axis.
     * @param tolerance_pixels Pick radius in picture pixels; negative answers a miss.
     * @param layer_mask       Layers this query picks.
     * @return The nearest line hit within tolerance, or a result whose `hit` is false.
     */
    LineIntersectionResult pickLine(double x, double y, double tolerance_pixels, std::uint32_t layer_mask = kAllLayers) const;

    /**
     * @brief Tests which drawn triangles of the picture intersect a screen-space rectangle.
     *
     * @details
     * - The rectangle is in the events' own pixel unit and must already be normalized (min <= max); the query maps
     *   its corners through the same `(x + 0.5) / extent` sample convention `pick()` uses. Boundaries are inclusive;
     *   a finite rectangle with a zero axis is a closed line.
     * - The presented snapshot wins over the live camera, and visibility, opacity, layer masks, transforms and
     *   active instances obey the same rules as `pick()`. Only triangle primitives participate.
     * - Triangles crossing the near plane are clipped in homogeneous clip space before perspective division; only
     *   triangles wholly in front of the near plane and inside the rectangle can be `contained`.
     * - Results are in deterministic scene-walk and triangle order. A non-finite or inverted rectangle, a dead
     *   picture, or a scene with nothing under the rectangle answers an empty list.
     *
     * @param rect       Normalized finite rectangle in the events' pixel coordinates.
     * @param layer_mask Layers this query picks; the caller's mask is used verbatim.
     * @return One result per visible geometry leaf with at least one intersecting triangle.
     */
    std::vector<RegionGeometryResult> pickRegion(const vn::math::Rect2d& rect,
                                                 std::uint32_t layer_mask = kAllLayers) const;

  private:
    /// The camera a pick aims with when no presented picture is given; borrowed.
    rptr<Camera> camera_ = nullptr;
    /// The scene a pick queries; borrowed.
    rptr<Scene> scene_ = nullptr;
    /// Pixels across (x) and down (y) the picture, in the unit the pointer's coordinates arrive in.
    vn::math::Vec2i pixel_extent_{};
    /// The picture the user is looking at when it is not the live camera; empty to aim with camera_.
    CameraSnapshot presented_{};
};

VN_GRAPHICS_NS_END
