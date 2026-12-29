#include <vine/graphics/RayIntersection.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ShaderAbi.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector2.hpp>

#include "DerivedStreamCache.hpp"
#include "LineStream.hpp"
#include "TriangleStream.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief The picker's write half of `Geometry::triangleTestCount()`.
 *
 * @details
 * - A picker that never ran a tree has no way to prove the tree paid off, and a geometry that lets anyone move its
 *   diagnostic can say anything. So the counter has one reader (public) and one writer (this, reached through
 *   friendship), and both live where the work happens.
 * - It is a friend type rather than a public method for the same reason `Mesh::buildBvh()` is not "add a million
 *   primitives": the number is evidence, not an input.
 */
struct GeometryPickStats {
    /**
     * @brief Records @p count exact triangle tests against @p geometry.
     *
     * @param geometry Geometry the tests were run on.
     * @param count    Triangle tests just performed.
     */
    static void record(const Geometry& geometry, std::uint64_t count) noexcept
    {
        geometry.triangle_tests_ += count;
    }
};

namespace
{

/// A triangle draw at or above this count prepares its draw BVH lazily on the first triangle pick that reaches it.
constexpr std::size_t kLazyPickTreeTriangleCount = 512u;

/**
 * @brief Computes the normal of a triangle.
 *
 * @param a Triangle vertex A.
 * @param b Triangle vertex B.
 * @param c Triangle vertex C.
 * @return Face normal (unit length).
 */
Vec3d faceNormal(const Vec3d& a, const Vec3d& b, const Vec3d& c)
{
    return (b - a).cross(c - a).normalized();
}

// Forward declaration: defined below but used by makeTriangleHit() and traverseMesh().
Vec3d toWorld(const Mat4d& m, double x, double y, double z);

/**
 * @brief Transforms a local-space vertex into world space.
 *
 * Uses a Point3 multiply so the translation part of the matrix is honoured;
 * multiplying a plain Vector3 would drop it.
 *
 * @param m  World matrix of the geometry.
 * @param x  Local x.
 * @param y  Local y.
 * @param z  Local z.
 * @return World-space vertex.
 */
Vec3d toWorld(const Mat4d& m, double x, double y, double z)
{
    const vn::math::Point3d p = m * vn::math::Point3d(x, y, z);
    return Vec3d(p.x, p.y, p.z);
}

/**
 * @brief Which hits a triangle walk reports, and therefore whether it may prune against the closest hit so far.
 *
 * @details
 * - kNearest is the closest-hit search: a hit that cannot become the nearest one is not worth reporting, so the
 *   walk may lower its distance limit as it goes - which is what lets a triangle tree skip subtrees.
 * - kAll is "every triangle hit", the AllHits mode: the SET of hits is the answer, so nothing may be pruned.
 *   The tree still culls by the ray itself; it just never skips by distance.
 */
enum class HitPolicy
{
    kNearest,
    kAll,
};

/**
 * @brief What one walk over a draw's triangles found.
 */
struct MeshWalk {
    bool        any   = false; ///< At least one triangle was hit.
    std::size_t tests = 0;     ///< Exact triangle tests run (see Geometry::triangleTestCount).
};

// Declared before its first use: a template that calls a later template needs the name visible at definition time, and
// relying on the compiler to find it at instantiation instead is not portable.
template <typename OnHit>
MeshWalk traverseMesh(const TriangleStream&                    stream,
                      const vn::geom::spatial::Bvh<double>*    tree,
                      const vn::geom::spatial::Rayd&           ray,
                      const Mat4d&                             world,
                      HitPolicy                                policy,
                      OnHit&&                                  on_hit);

/**
 * @brief Walks every TRIANGLE primitive of @p geometry and reports each hit it produces.
 *
 * A geometry is a set of primitives, and only the triangle ones are surfaces: a mesh drawn with its edge
 * lines and a selected-point set has one triangle primitive and two that cannot be hit. Each hit is tagged
 * with the primitive it came from, so a caller can tell "which part of the asset" from "which geometry".
 *
 * @param geometry  Geometry to intersect.
 * @param ray       The ray, in world space.
 * @param world     The geometry's world matrix.
 * @param policy    Whether only the closest hit matters (permits pruning) or every hit does.
 * @param visit     Called for every hit (receives it by value, already tagged).
 */
template <typename Visit>
void forEachTriangleHit(const sptr<Geometry>& geometry, const vn::geom::spatial::Rayd& ray, const Mat4d& world, HitPolicy policy,
                        Visit&& visit, detail::DerivedStreamCache* cache = nullptr)
{
    if (geometry == nullptr) {
        return;
    }
    Aabbd       local_bounds = Aabbd::empty();
    bool        bounds_ready = false;
    const auto  may_hit = [&](const Mat4d& placement) {
        if (!bounds_ready) {
            local_bounds = cache != nullptr ? detail::derivedLocalBounds(*geometry, *cache) : geometry->localBounds();
            bounds_ready = true;
        }
        if (!local_bounds.isValid()) {
            return true; // no cached data box: the triangle walk still decides
        }
        const Aabbd world_bounds = local_bounds.transformed(placement);
        vn::geom::spatial::RayHitd ignored;
        return world_bounds.isValid() && world_bounds.intersectWith(ray, ignored);
    };
    std::size_t tests = 0u;
    for (std::size_t index = 0; index < geometry->primitiveCount(); ++index) {
        const Primitive* primitive = geometry->primitive(index);
        if (primitive == nullptr || !isTriangleTopology(primitive->topology)) {
            continue; // a line or point primitive is not a surface
        }
        // One stream for the whole draw, and the tree prepared over that same stream: the linear walk, the tree's
        // build and the ordinal a tree query reports all take "which triangle is number t" from here.
        const DrawTriangleStream view(*geometry, index);
        if (!view.valid()) {
            continue;
        }
        const TriangleStream& stream = view.stream();
        const vn::geom::spatial::Bvh<double>* tree = cache == nullptr ? geometry->bvh(index) : nullptr;
        std::shared_ptr<const Geometry::Bvh>   shared_tree;
        bool tree_checked = false;
        const auto active_tree = [&]() -> const vn::geom::spatial::Bvh<double>* {
            if (!tree_checked) {
                tree_checked = true;
                if (cache != nullptr) {
                    if (geometry->triangleCount(index) >= kLazyPickTreeTriangleCount) {
                        // SCENE PICKS CONSULT THE SCENE CACHE: a large draw's tree is built lazily on the first ray
                        // that reaches its bounds and shared by every placement of the same immutable stream. The
                        // leaf's own slot adopts the shared handle without building a second tree (direct callers
                        // still keep per-object prepareBvh() behaviour).
                        shared_tree = cache->triangleTree(*geometry, index);
                        if (shared_tree != nullptr) {
                            tree = shared_tree.get();
                            if (geometry->bvh(index) != tree) {
                                (void)geometry->adoptBvh(index, shared_tree);
                            }
                        }
                    }
                }
                else if (tree == nullptr && geometry->triangleCount(index) >= kLazyPickTreeTriangleCount) {
                    // LAZY DRAW TREE: opening a model builds no picking tree; the first pick whose ray reaches the
                    // draw pays its build once, and later picks share the cached tree through Geometry::bvh().
                    if (geometry->prepareBvh(index)) {
                        tree = geometry->bvh(index);
                    }
                }
            }
            return tree;
        };
        const auto tag = [&](RayIntersectionResult& hit, std::uint32_t instance) {
            hit.primitiveIndex = static_cast<std::uint32_t>(index);
            hit.geometry       = geometry;
            hit.instanceIndex  = instance;
        };
        if (!primitive->hasInstances()) {
            if (!may_hit(world)) {
                continue;
            }
            tests += traverseMesh(stream, active_tree(), ray, world, policy, [&](const RayIntersectionResult& hit) {
                RayIntersectionResult tagged = hit;
                tag(tagged, std::numeric_limits<std::uint32_t>::max());
                visit(tagged);
            }).tests;
            continue;
        }
        const std::size_t instances = primitive->instanceCount();
        for (std::size_t instance = 0; instance < instances; ++instance) {
            const std::optional<Mat4d> matrix = primitive->instanceMatrix(instance);
            if (!matrix.has_value()) {
                continue; // the buffer shrank under the visible count
            }
            const Mat4d placement = world * *matrix;
            if (!may_hit(placement)) {
                continue;
            }
            tests += traverseMesh(stream, active_tree(), ray, placement, policy, [&](const RayIntersectionResult& hit) {
                RayIntersectionResult tagged = hit;
                tag(tagged, static_cast<std::uint32_t>(instance));
                visit(tagged);
            }).tests;
        }
    }
    // The witness of the tree cache: what this pick cost, so a caller can see whether prepareBvh() paid off.
    GeometryPickStats::record(*geometry, tests);
}

/**
 * @brief Conservative world-space rejection of one container subtree against a triangle ray.
 *
 * @details
 * - The container's cached `subtreeBounds()` is kept in its own frame; placing it once with the traversal's
 *   accumulated world matrix gives the box of everything below. A ray that misses that box cannot touch a triangle
 *   of the subtree and a miss costs no leaf traversal (`G10`).
 * - A subtree whose bounds are unknown (a custom node that answers only in world space) or empty answers "may hit":
 *   the walk stays correct for every node kind, and only loses pruning where it has no trusted box.
 *
 * @param node  Container to test; borrowed.
 * @param world Accumulated world matrix of @p node.
 * @param ray   World-space ray.
 * @return true when the subtree may contain a hit.
 */
bool nodeMayHitTriangleRay(const Node& node, const Mat4d& world, const vn::geom::spatial::Rayd& ray)
{
    const std::optional<Aabbd> local_bounds = node.subtreeBounds();
    if (!local_bounds.has_value() || !local_bounds->isValid()) {
        return true;
    }
    const Aabbd world_bounds = local_bounds->transformed(world);
    if (!world_bounds.isValid()) {
        return true;
    }
    vn::geom::spatial::RayHitd hit;
    return world_bounds.intersectWith(ray, hit);
}

/**
 * @brief Conservative rejection of an axis-aligned box for a tolerant line query.
 *
 * @details
 * - A line hit may lie outside the exact zero-thickness ray, so the box is inflated by the tolerance at its farthest
 *   point along the ray before the slab test. For any point inside the box with a non-negative ray projection `t`,
 *   `t <= t_far`; a monotone tolerance satisfies `radiusAt(t) <= radiusAt(max(0, t_far))`, so inflating by that one
 *   value contains every point that can hit while staying tighter than a bounding sphere on an elongated chunk.
 * - Non-negative screen-derived tolerance coefficients are clamped to zero here, so a direct caller's negative field
 *   cannot shrink the inflation below the exact walk's acceptance radius.
 *
 * @param local_bounds Box in the geometry's/placement's local frame.
 * @param world        Placement of @p local_bounds.
 * @param ray          World-space ray (unit direction).
 * @param tolerance    World tolerance attached to the ray.
 * @return true when the placed box may contain a segment within @p tolerance.
 */
bool lineBoxMayHit(const Aabbd& local_bounds, const Mat4d& world, const vn::geom::spatial::Rayd& ray,
                   const LinePickTolerance& tolerance)
{
    if (!local_bounds.isValid()) {
        return true;
    }
    const Aabbd world_bounds = local_bounds.transformed(world);
    if (!world_bounds.isValid()) {
        return true;
    }
    const vn::math::Point3d center = world_bounds.center();
    const auto              size   = world_bounds.size();
    const Vec3d             origin(ray.origin.x, ray.origin.y, ray.origin.z);
    const Vec3d             direction(ray.direction.x, ray.direction.y, ray.direction.z);
    const Vec3d             to_center(center.x - origin.x, center.y - origin.y, center.z - origin.z);
    const double            half_x = 0.5 * size.x;
    const double            half_y = 0.5 * size.y;
    const double            half_z = 0.5 * size.z;
    const double            t_far  = to_center.dot(direction) + std::abs(direction.x) * half_x +
                                     std::abs(direction.y) * half_y + std::abs(direction.z) * half_z;
    const double            radius = std::max(0.0, tolerance.constant) +
                                     std::max(0.0, tolerance.per_distance) * std::max(0.0, t_far);
    const vn::math::Point3d minimum = world_bounds.min();
    const vn::math::Point3d maximum = world_bounds.max();
    const Aabbd             inflated(vn::math::Point3d(minimum.x - radius, minimum.y - radius, minimum.z - radius),
                                     vn::math::Point3d(maximum.x + radius, maximum.y + radius, maximum.z + radius));
    vn::geom::spatial::RayHitd hit;
    return inflated.intersectWith(ray, hit);
}

/**
 * @brief Conservative world-space rejection of one container subtree against a tolerant line query.
 *
 * @param node      Container to test; borrowed.
 * @param world     Accumulated world matrix of @p node.
 * @param ray       World-space ray.
 * @param tolerance World tolerance attached to the ray.
 * @return true when the node's subtree may contain a line hit within tolerance.
 */
bool nodeMayHitLineRay(const Node& node, const Mat4d& world, const vn::geom::spatial::Rayd& ray,
                       const LinePickTolerance& tolerance)
{
    const std::optional<Aabbd> local_bounds = node.subtreeBounds();
    return !local_bounds.has_value() || lineBoxMayHit(*local_bounds, world, ray, tolerance);
}

/**
 * @brief Conservative half-line intersection with an axis-aligned box in the ray's own space.
 *
 * @details
 * - The direction need not be unit length: `t` is the parameter along `origin + t * direction` (the conformal local
 *   ray uses the inverse placement's linear part, whose parameter equals the world ray distance).
 * - A box that contains the ray origin intersects at `t = 0`; a direction that is zero on one axis only constrains
 *   that axis by containment.
 *
 * @param origin Ray origin.
 * @param direction Ray direction (non-zero).
 * @param box Box in the same space.
 * @return true when the half-line `t >= 0` touches @p box.
 */
bool rayIntersectsBox(const Vec3d& origin, const Vec3d& direction, const Aabbd& box)
{
    if (!box.isValid()) {
        return true;
    }
    const vn::math::Point3d minimum = box.min();
    const vn::math::Point3d maximum = box.max();
    const std::array<double, 3> o{ origin.x, origin.y, origin.z };
    const std::array<double, 3> d{ direction.x, direction.y, direction.z };
    const std::array<double, 3> lo{ minimum.x, minimum.y, minimum.z };
    const std::array<double, 3> hi{ maximum.x, maximum.y, maximum.z };
    double                      t_min = 0.0;
    double                      t_max = std::numeric_limits<double>::infinity();
    for (std::size_t axis = 0u; axis < 3u; ++axis) {
        if (std::abs(d[axis]) <= 1.0e-30) {
            if (o[axis] < lo[axis] || o[axis] > hi[axis]) {
                return false;
            }
            continue;
        }
        const double inv = 1.0 / d[axis];
        double       first = (lo[axis] - o[axis]) * inv;
        double       second = (hi[axis] - o[axis]) * inv;
        if (first > second) {
            std::swap(first, second);
        }
        t_min = std::max(t_min, first);
        t_max = std::min(t_max, second);
        if (t_min > t_max) {
            return false;
        }
    }
    return t_max >= t_min;
}

/**
 * @brief Conservative tolerant node test for a conformal placement's local-space segment tree.
 *
 * @details
 * - A node box lives in the geometry's local frame. For a conformal placement (`world = scale * orthogonal`), a
 *   local distance of `d` is a world distance of `d * scale`, and the local ray parameter along `origin + t *
 *   local_direction` equals the WORLD ray distance `t` (the inverse linear map scales direction and origin together).
 * - The largest world ray distance over the node box is therefore computed in local space as the projection of the
 *   box's farthest corner; the world tolerance at that distance is converted to LOCAL units by dividing by the
 *   scale before the slab test. This cannot reject a true hit: every segment in the box lies within that inflated box
 *   whenever its exact world distance is within the tolerance.
 * - Non-conformal placements never use this test (they use the conservative world-space transformed-box test or the
 *   exact linear world walk).
 *
 * @param node_bounds Local-space node box.
 * @param origin Local ray origin.
 * @param direction Local ray direction (un-normalized; parameter equals world ray distance).
 * @param dir_len_sq Squared length of @p direction (> 0).
 * @param scale Uniform conformal scale (> 0).
 * @param tolerance World tolerance attached to the ray.
 * @return true when the node may contain a segment within tolerance.
 */
bool conformalSegmentNodeMayHit(const Aabbd& node_bounds, const Vec3d& origin, const Vec3d& direction,
                                double dir_len_sq, double scale, const LinePickTolerance& tolerance)
{
    if (!node_bounds.isValid()) {
        return true;
    }
    if (!(dir_len_sq > 0.0) || !(scale > 0.0)) {
        return true;
    }
    const vn::math::Point3d minimum = node_bounds.min();
    const vn::math::Point3d maximum = node_bounds.max();
    const Vec3d center(0.5 * (minimum.x + maximum.x), 0.5 * (minimum.y + maximum.y),
                       0.5 * (minimum.z + maximum.z));
    const Vec3d half(0.5 * (maximum.x - minimum.x), 0.5 * (maximum.y - minimum.y),
                     0.5 * (maximum.z - minimum.z));
    const double projected_center = (center - origin).dot(direction);
    const double reach            = std::abs(direction.x) * half.x + std::abs(direction.y) * half.y +
                                    std::abs(direction.z) * half.z;
    const double t_far            = (projected_center + reach) / dir_len_sq;
    const double world_radius     = std::max(0.0, tolerance.constant) +
                                    std::max(0.0, tolerance.per_distance) * std::max(0.0, t_far);
    const double local_radius     = world_radius / scale;
    const Aabbd  inflated(vn::math::Point3d(minimum.x - local_radius, minimum.y - local_radius,
                                            minimum.z - local_radius),
                          vn::math::Point3d(maximum.x + local_radius, maximum.y + local_radius,
                                            maximum.z + local_radius));
    return rayIntersectsBox(origin, direction, inflated);
}

/**
 * @brief Walks the visible geometry leaves under a node, applying the collection's folding gates once.
 *
 * @details
 * - ONE place states the walk every scene query shares: visibility, folded opacity, subtree layer union, resolved
 *   layers, top-down world accumulation and container bounds pruning. A Geometry leaf must match the layer mask; a
 *   container stands for structure and is never pruned by the mask, only its subtree union gate applies.
 * - The placement is accumulated as `child_world = parent_world * localTransformMatrix()`, one product per node,
 *   instead of a `worldMatrix()` ancestor walk per leaf. A container's cached `subtreeBounds()` is tested in world
 *   space before its children are entered; a Geometry leaf leaves its own bounds test to the geometry query, which
 *   also knows the per-primitive and per-instance placements and the lazy draw tree.
 * - A container whose subtree bounds are unknown or empty is not pruned, so the walk stays sound for every node kind.
 *
 * @tparam NodeMayHit     Callable `(const Node&, const Mat4d&) -> bool` answering whether a container may contain a hit.
 * @tparam VisitGeometry  Callable `(const sptr<Geometry>&, const Mat4d&)` receiving each matching leaf and its world.
 * @param node              Subtree root; null is ignored.
 * @param parent_world      Accumulated world transform of @p node's parent.
 * @param inherited_layers  Layers inherited from ancestors (kDefaultLayer at the top).
 * @param layer_mask        Layers this query picks.
 * @param inherited_opacity Opacity folded above @p node (Scene::opacity() at the top).
 * @param node_may_hit      Container bounds reject.
 * @param visit_geometry    Leaf callback.
 */
template <typename NodeMayHit, typename VisitGeometry>
void walkPickableGeometry(const sptr<Node>& node, const Mat4d& parent_world, const std::uint32_t inherited_layers,
                          const std::uint32_t layer_mask, const float inherited_opacity,
                          const NodeMayHit& node_may_hit, VisitGeometry&& visit_geometry)
{
    if (node == nullptr || !node->isVisible()) {
        return;
    }
    // A FULLY FADED SUBTREE IS NOT PICKED: the fold multiplies every ancestor's multiplier into this value, so a zero
    // is zero for everything below (see the bake's own prune) - a faded-out part must not catch clicks.
    const float opacity = inherited_opacity * node->opacity();
    if (opacity <= 0.0F) {
        return;
    }
    if ((node->subtreeLayerUnion(inherited_layers) & layer_mask) == 0u) {
        return; // no resolved layer in this subtree can match: skip it whole (see Node::subtreeLayerUnion)
    }
    const std::uint32_t layers = node->layers().value_or(inherited_layers);
    const Mat4d         world  = parent_world * node->localTransformMatrix();
    if (const sptr<Geometry> geometry = vn::dynamic_pointer_cast<Geometry>(node)) {
        if ((layers & layer_mask) == 0u) {
            return;
        }
        visit_geometry(geometry, world);
        return;
    }
    const auto* group = obj_cast<Group>(node.get());
    if (group == nullptr || !node_may_hit(*node, world)) {
        return;
    }
    for (const auto& child : group->children()) {
        walkPickableGeometry(child, world, layers, layer_mask, opacity, node_may_hit, visit_geometry);
    }
}

/**
 * @brief Builds the world-space hit record for a triangle that was hit.
 *
 * @param a               Triangle vertex A (local).
 * @param b               Triangle vertex B (local).
 * @param c               Triangle vertex C (local).
 * @param local_ray       The ray in the mesh's local space (unit direction).
 * @param t               Hit distance along the local ray.
 * @param triangle_index  Triangle index within the mesh.
 * @param ray             The world-space ray.
 * @param world           World matrix of the geometry.
 * @param mirrored        Whether @p world has a negative determinant (the caller computes it once per walk).
 * @return The populated hit result (hit == true).
 */
RayIntersectionResult makeTriangleHit(const Vec3d&             a,
                                      const Vec3d&             b,
                                      const Vec3d&             c,
                                      const vn::geom::spatial::Rayd& local_ray,
                                      double                   t,
                                      std::size_t              triangle_index,
                                      const vn::geom::spatial::Rayd& ray,
                                      const Mat4d&             world,
                                      const bool               mirrored)
{
    RayIntersectionResult   r;
    const vn::math::Point3d local_hit = local_ray.pointAt(t);
    const Vec3d             world_hit = toWorld(world, local_hit.x, local_hit.y, local_hit.z);
    r.hit                             = true;
    r.point                           = world_hit;
    r.normal = faceNormal(toWorld(world, a.x, a.y, a.z), toWorld(world, b.x, b.y, b.z), toWorld(world, c.x, c.y, c.z));
    // A REFLECTED PLACEMENT REVERSES THE WINDING, NOT THE AUTHORED SIDE: the world-space cross product is
    // det(M) * M^-T * n_local, so a negative determinant turns the world normal inward. The renderer flips the
    // front face for the same placement (DrawItem::reversesWinding); the picker must report the same authored
    // side, or snapping and orientation read a normal the picture does not show.
    if (mirrored) {
        r.normal = -r.normal;
    }
    r.distance = (world_hit - Vec3d(ray.origin.x, ray.origin.y, ray.origin.z)).length();
    r.triangleIndex                 = triangle_index;
    return r;
}

/**
 * @brief Walks a draw's triangles and calls on_hit for each hit it reports.
 *
 * Two walks, ONE set of ordinals. Without a tree the geometry is rejected when the ray misses its world-space AABB
 * (cheap slab test) and then every triangle is tested. With a tree the tree's own boxes do that rejection and the
 * walk only tests the candidates it hands out - the exact test, the reported ordinal and the hit record are the same
 * code in both cases, so the two answers can only differ in what they cost.
 *
 * Triangles are tested in LOCAL space: the ray is transformed once instead of transforming every vertex into world
 * space, which removes a 4x4 multiply per vertex and naturally honours non-uniform scaling. The ray is normalized on
 * the way in - geometry's Ray keeps its direction unit length - so the t it reports can be replayed with pointAt().
 *
 * A SINGULAR world matrix is rejected here, before the local space is built.
 * Matrix4x4::inverted() cannot report failure — it returns the original matrix
 * unchanged — so an inversion that was not checked silently tested the ray in
 * a space that is not the geometry's at all, which reports a hit for content
 * the ray never crossed (or misses content it did): a wrong answer from a
 * function whose whole contract is the answer. A world transform that
 * collapses a dimension has no volume to intersect, so nothing is picked
 * there — the same visible outcome as a hidden node.
 *
 * @param stream     The draw's triangle stream; its ordinal IS the reported triangleIndex, so a tree built over the
 *                   same stream reports the same number.
 * @param tree       The tree prepared over @p stream, or null to walk every triangle.
 * @param ray        The world-space ray.
 * @param world      World matrix of the geometry.
 * @param policy     Whether only the closest hit matters (then the walk may prune by distance).
 * @param on_hit     Invoked for each reported triangle hit with its hit result.
 * @return Whether anything was hit and how many exact triangle tests it took.
 */
template <typename OnHit>
MeshWalk traverseMesh(const TriangleStream&                    stream,
                      const vn::geom::spatial::Bvh<double>*    tree,
                      const vn::geom::spatial::Rayd&           ray,
                      const Mat4d&                             world,
                      HitPolicy                                policy,
                      OnHit&&                                  on_hit)
{
    MeshWalk walk;
    if (stream.positions().empty()) {
        return walk;
    }

    // Copy first: invert() reports failure by returning false and leaving the matrix as it was
    // (see the note above), so the check has to be on THIS copy, not on the caller's matrix.
    Mat4d inv = world;
    if (!inv.invert()) {
        return walk; // singular world transform: no local space to test the ray in
    }
    const Vec3d local_origin = toWorld(inv, ray.origin.x, ray.origin.y, ray.origin.z);
    const Vec3d local_dir    = toWorld(inv, ray.origin.x + ray.direction.x, ray.origin.y + ray.direction.y, ray.origin.z + ray.direction.z) - local_origin;

    // geometry's ray keeps its direction unit length, so a hit parameter is a distance in this local space.
    const vn::geom::spatial::Rayd local_ray(vn::math::Point3d(local_origin.x, local_origin.y, local_origin.z), local_dir);

    const auto vertex = [&](std::uint32_t index) {
        const auto& p = stream.positions()[index];
        return Vec3d(p.x, p.y, p.z);
    };

    // The distance limit a hit must beat to be worth reporting. It stays infinite when every hit matters, which is
    // what keeps the AllHits answer identical to the linear walk's.
    double     limit    = std::numeric_limits<double>::infinity();
    const bool mirrored = world.determinant() < 0.0;

    const auto test = [&](std::size_t triangle) {
        const auto corners = stream.triangleAt(triangle);
        if (!corners) {
            return; // a corner that names no stored vertex is not a triangle of this draw
        }
        const Vec3d                a = vertex((*corners)[0]);
        const Vec3d                b = vertex((*corners)[1]);
        const Vec3d                c = vertex((*corners)[2]);
        vn::geom::spatial::RayHitd local_hit;
        ++walk.tests;
        if (!vn::geom::spatial::intersectTriangle(local_ray,
                                                 vn::math::Point3d(a.x, a.y, a.z),
                                                 vn::math::Point3d(b.x, b.y, b.z),
                                                 vn::math::Point3d(c.x, c.y, c.z),
                                                 local_hit)) {
            return;
        }
        if (local_hit.t > limit) {
            return; // cannot become the closest hit, and only the closest hit matters
        }
        if (policy == HitPolicy::kNearest) {
            limit = local_hit.t;
        }
        walk.any = true;
        on_hit(makeTriangleHit(a, b, c, local_ray, local_hit.t, triangle, ray, world, mirrored));
    };

    if (tree != nullptr) {
        tree->forEachRay(local_ray, [&](const vn::geom::spatial::Bvh<double>::PrimId id, const Aabbd&, double& max_t) {
            // The tree hands over its own working limit, and a closer hit tightens it - which is what prunes the rest
            // of the tree. A "every hit matters" walk keeps the limit infinite instead.
            limit = policy == HitPolicy::kNearest ? max_t : std::numeric_limits<double>::infinity();
            test(static_cast<std::size_t>(id));
            if (policy == HitPolicy::kNearest) {
                max_t = limit;
            }
            return true;
        });
        return walk;
    }

    const std::size_t count = stream.triangleCount();
    for (std::size_t triangle = 0; triangle < count; ++triangle) {
        test(triangle);
    }
    return walk;
}

/**
 * @brief Computes the closest approach between a ray and one world-space segment.
 *
 * @details
 * - The ray is `origin + t * direction` with a unit direction and `t >= 0`; the segment is `a + s * (b - a)` with
 *   `s` clamped to [0, 1]. The returned distance is the perpendicular distance from the closest ray point to the
 *   chosen segment point, and @p ray_distance is the ray parameter of that closest ray point.
 *
 * @param ray          World ray.
 * @param a            Segment start (world space).
 * @param b            Segment end (world space).
 * @param ray_distance Receives the closest ray parameter (>= 0).
 * @param point        Receives the closest point on the segment.
 * @return Perpendicular distance between the ray and the segment.
 */
double closestRaySegment(const vn::geom::spatial::Rayd& ray,
                         const Vec3d&                   a,
                         const Vec3d&                   b,
                         double&                        ray_distance,
                         Vec3d&                         point)
{
    const Vec3d origin(ray.origin.x, ray.origin.y, ray.origin.z);
    const Vec3d direction(ray.direction.x, ray.direction.y, ray.direction.z);
    const Vec3d edge = b - a;
    const double edge_length_sq = edge.dot(edge);
    if (edge_length_sq <= 1e-24) {
        const double t = std::max(0.0, (a - origin).dot(direction));
        ray_distance    = t;
        point           = a;
        return (origin + direction * t - a).length();
    }

    const Vec3d  from_origin   = a - origin;
    const double edge_dot_dir  = edge.dot(direction);
    const double edge_dot_ao   = edge.dot(from_origin);
    const double dir_dot_ao    = direction.dot(from_origin);
    const double denom         = edge_length_sq - edge_dot_dir * edge_dot_dir;
    double       s             = 0.0;
    if (denom > 1e-12) {
        s = (edge_dot_dir * dir_dot_ao - edge_dot_ao) / denom;
    }
    else {
        s = -edge_dot_ao / edge_length_sq; // parallel: project the ray origin onto the segment
    }
    s = std::clamp(s, 0.0, 1.0);

    // Re-project the ray point at the unconstrained parameter onto the segment, then clamp the ray parameter. One
    // refinement is enough for a convex segment and keeps both endpoints exact.
    Vec3d  segment_point = a + edge * s;
    double t             = std::max(0.0, (segment_point - origin).dot(direction));
    const Vec3d ray_point = origin + direction * t;
    s                     = std::clamp((ray_point - a).dot(edge) / edge_length_sq, 0.0, 1.0);
    segment_point         = a + edge * s;
    t                     = std::max(0.0, (segment_point - origin).dot(direction));
    ray_distance          = t;
    point                 = segment_point;
    return (origin + direction * t - segment_point).length();
}

/**
 * @brief Describes whether an affine placement is conformal (rotation/reflection plus uniform scale).
 *
 * @details
 * - Only a conformal placement preserves closest-point pairs and scales all lengths by one factor. A rigid CAD
 *   placement or a uniformly scaled part takes the local-space line walk; a non-uniform/sheared placement falls
 *   back to the exact world-space walk so its anisotropic metric cannot change which segment is nearest.
 */
struct LinePlacementMetric {
    bool   conformal{ false };
    double scale{ 1.0 };
};

LinePlacementMetric placementMetric(const Mat4d& m)
{
    const Vec3d c0(m.element(0, 0), m.element(1, 0), m.element(2, 0));
    const Vec3d c1(m.element(0, 1), m.element(1, 1), m.element(2, 1));
    const Vec3d c2(m.element(0, 2), m.element(1, 2), m.element(2, 2));
    const double l0 = c0.dot(c0);
    const double l1 = c1.dot(c1);
    const double l2 = c2.dot(c2);
    const double largest = std::max({ l0, l1, l2 });
    if (!(largest > 0.0) || !std::isfinite(largest)) {
        return {};
    }
    const double length_tolerance = largest * 1.0e-9;
    if (std::abs(l0 - l1) > length_tolerance || std::abs(l0 - l2) > length_tolerance ||
        std::abs(c0.dot(c1)) > length_tolerance || std::abs(c0.dot(c2)) > length_tolerance ||
        std::abs(c1.dot(c2)) > length_tolerance) {
        return {};
    }
    return LinePlacementMetric{ true, std::sqrt(l0) };
}

/**
 * @brief Closest approach between an arbitrary-direction ray and a segment in the ray's own space.
 *
 * @details
 * - Directions are not required to be unit length: the ray parameter `s` is the parameter of
 *   `origin + s * direction` (and for a ray mapped from a unit world ray it is the world distance along it).
 * - The quadratic over `s >= 0`, `u in [0, 1]` is convex; an interior stationary point is used when it lies in
 *   the domain, otherwise the three boundary edges supply the minimum.
 *
 * @param origin      Ray origin.
 * @param direction   Ray direction; its squared length is @p dir_len_sq.
 * @param dir_len_sq  squared length of @p direction (> 0).
 * @param a           Segment start.
 * @param b           Segment end.
 * @param ray_param   Receives closest ray parameter (>= 0).
 * @param point       Receives closest point on the segment.
 * @return Perpendicular distance in this space.
 */
double closestLocalRaySegment(const Vec3d& origin,
                              const Vec3d& direction,
                              double       dir_len_sq,
                              const Vec3d& a,
                              const Vec3d& b,
                              double&      ray_param,
                              Vec3d&       point)
{
    const Vec3d  edge  = b - a;
    const double edge_len_sq = edge.dot(edge);
    const Vec3d  w     = origin - a;
    const double dw    = direction.dot(w);
    const double ew    = edge.dot(w);
    double       s     = 0.0;
    double       u     = 0.0;

    if (edge_len_sq <= 1e-24) {
        s = std::max(0.0, -dw / dir_len_sq);
    }
    else {
        const double de  = direction.dot(edge);
        const double det = dir_len_sq * edge_len_sq - de * de;
        bool         solved = false;
        if (det > 1e-24 * dir_len_sq * edge_len_sq) {
            const double s_candidate = (de * ew - edge_len_sq * dw) / det;
            const double u_candidate = (dir_len_sq * ew - de * dw) / det;
            if (s_candidate >= 0.0 && u_candidate >= 0.0 && u_candidate <= 1.0) {
                s      = s_candidate;
                u      = u_candidate;
                solved = true;
            }
        }
        if (!solved) {
            const auto distance_sq = [&](const double sc, const double uc) {
                const Vec3d delta = w + direction * sc - edge * uc;
                return delta.dot(delta);
            };
            const double s_u0 = std::max(0.0, -dw / dir_len_sq);
            const double s_u1 = std::max(0.0, -(dw - de) / dir_len_sq);
            const double u_s0 = std::clamp(ew / edge_len_sq, 0.0, 1.0);
            double       best = distance_sq(s_u0, 0.0);
            s                  = s_u0;
            u                  = 0.0;
            const double at_u1 = distance_sq(s_u1, 1.0);
            if (at_u1 < best) {
                best = at_u1;
                s    = s_u1;
                u    = 1.0;
            }
            const double at_s0 = distance_sq(0.0, u_s0);
            if (at_s0 < best) {
                s = 0.0;
                u = u_s0;
            }
        }
    }
    ray_param = s;
    point     = a + edge * u;
    return (origin + direction * s - point).length();
}

/**
 * @brief Walks every line/segment primitive of @p geometry and reports each hit within @p tolerance.
 *
 * @details
 * - Rigid and uniformly scaled placements are queried in the geometry's LOCAL space (the same trick the triangle
 *   picker uses): the ray is transformed once per placement and the per-segment walk avoids transforming both
 *   endpoints of every segment. A conformal placement preserves closest-point pairs and scales distances by one
 *   factor, so its local distance is multiplied back by that factor before the world tolerance test; non-conformal
 *   placements take the exact world-space walk.
 * - A line primitive at or above @ref detail::kLazyPickTreeSegmentCount uses the scene cache's lazy segment BVH
 *   when a scene context is present. The node test is conservative in the placement's metric: conformal placements
 *   convert the world tolerance at the node's farthest ray distance into local units; non-conformal placements use
 *   the equally conservative world-space transformed-node test. The exact distance test and the original segment
 *   ordinal still decide the hit (candidates are visited in ordinal order so ties match the linear walk). A small
 *   primitive, a direct (scene-less) query, or an unindexable stream walks linearly with the exact same test.
 * - The geometry's cached local bounds (shared through the scene cache when present) give a conservative
 *   tolerance-aware slab rejection before any segment or tree is read, so a ray that misses the bounds builds
 *   nothing.
 *
 * @param geometry  Geometry to intersect.
 * @param ray       World-space ray.
 * @param world     World matrix of the geometry.
 * @param tolerance Screen-derived world tolerance.
 * @param visit     Called for every hit (receives it by value, already tagged).
 * @param cache     Scene-owned derived cache, or null for a direct per-geometry query.
 */
template <typename Visit>
void forEachLineHit(const sptr<Geometry>&          geometry,
                    const vn::geom::spatial::Rayd& ray,
                    const Mat4d&                   world,
                    const LinePickTolerance&       tolerance,
                    Visit&&                        visit,
                    detail::DerivedStreamCache*    cache = nullptr)
{
    if (geometry == nullptr) {
        return;
    }
    const AttributeChannel* positions = geometry->buffer(attributeLocation(VertexAttribute::Position));
    if (positions == nullptr || positions->components < 3u || positions->empty()) {
        return;
    }
    const Aabbd local_bounds =
      cache != nullptr ? detail::derivedLocalBounds(*geometry, *cache) : geometry->localBounds();

    for (std::size_t primitive_index = 0u; primitive_index < geometry->primitiveCount(); ++primitive_index) {
        const Primitive* primitive = geometry->primitive(primitive_index);
        if (primitive == nullptr ||
            (primitive->topology != Topology::Lines && primitive->topology != Topology::LineStrip)) {
            continue;
        }
        const LineSegmentView segments(*geometry, primitive_index);
        if (!segments.valid() || segments.segmentCount() == 0u) {
            continue;
        }
        const auto emit = [&](const std::uint32_t instance, const std::size_t segment, const Vec3d& point,
                              const double ray_distance) {
            LineIntersectionResult hit;
            hit.hit            = true;
            hit.point          = point;
            hit.distance       = ray_distance;
            hit.geometry       = geometry;
            hit.instanceIndex  = instance;
            hit.primitiveIndex = static_cast<std::uint32_t>(primitive_index);
            hit.segmentIndex   = segment;
            visit(hit);
        };
        const auto walk = [&](const Mat4d& placement, const std::uint32_t instance) {
            if (!lineBoxMayHit(local_bounds, placement, ray, tolerance)) {
                return;
            }
            Mat4d inv = placement;
            if (!inv.invert()) {
                return;
            }
            const Vec3d local_origin = toWorld(inv, ray.origin.x, ray.origin.y, ray.origin.z);
            const Vec3d local_dir = toWorld(inv, ray.origin.x + ray.direction.x, ray.origin.y + ray.direction.y,
                                            ray.origin.z + ray.direction.z) - local_origin;
            const double dir_len_sq = local_dir.dot(local_dir);
            if (!(dir_len_sq > 0.0)) {
                return;
            }
            const LinePlacementMetric metric = placementMetric(placement);
            std::shared_ptr<const detail::SegmentBvh> tree;
            if (cache != nullptr && segments.segmentCount() >= detail::kLazyPickTreeSegmentCount) {
                tree = cache->segmentTree(*geometry, primitive_index);
            }
            const auto test_segment = [&](const std::size_t segment) {
                Vec3d local_a;
                Vec3d local_b;
                if (!segments.segmentAt(segment, local_a, local_b)) {
                    return;
                }
                if (cache != nullptr) {
                    cache->recordSegmentTest();
                }
                if (metric.conformal) {
                    double ray_distance = 0.0;
                    Vec3d  local_point;
                    const double local_distance =
                      closestLocalRaySegment(local_origin, local_dir, dir_len_sq, local_a, local_b, ray_distance,
                                             local_point);
                    if (local_distance * metric.scale > tolerance.radiusAt(ray_distance)) {
                        return;
                    }
                    const Vec3d point = toWorld(placement, local_point.x, local_point.y, local_point.z);
                    emit(instance, segment, point, ray_distance);
                    return;
                }
                const Vec3d a = toWorld(placement, local_a.x, local_a.y, local_a.z);
                const Vec3d b = toWorld(placement, local_b.x, local_b.y, local_b.z);
                double      ray_distance = 0.0;
                Vec3d       point;
                const double distance = closestRaySegment(ray, a, b, ray_distance, point);
                if (distance > tolerance.radiusAt(ray_distance)) {
                    return;
                }
                emit(instance, segment, point, ray_distance);
            };

            if (tree == nullptr) {
                if (cache != nullptr) {
                    cache->recordLinearSegmentWalk();
                }
                for (std::size_t segment = 0u; segment < segments.segmentCount(); ++segment) {
                    test_segment(segment);
                }
                return;
            }
            if (cache != nullptr) {
                cache->recordSegmentTreeQuery();
            }
            std::vector<std::uint32_t> candidates;
            std::array<std::uint32_t, 128> stack{};
            std::size_t                    top = 0u;
            stack[top++] = 0u;
            while (top > 0u) {
                const std::uint32_t node_index = stack[--top];
                if (node_index >= tree->nodes.size()) {
                    continue;
                }
                const detail::SegmentBvhNode& node = tree->nodes[node_index];
                const bool may_hit =
                  metric.conformal
                    ? conformalSegmentNodeMayHit(node.bounds, local_origin, local_dir, dir_len_sq, metric.scale,
                                                 tolerance)
                    : lineBoxMayHit(node.bounds, placement, ray, tolerance);
                if (!may_hit) {
                    continue;
                }
                if (node.count != 0u) {
                    for (std::uint32_t slot = 0u; slot < node.count; ++slot) {
                        const std::uint32_t ordinal_slot = node.first + slot;
                        if (ordinal_slot < tree->order.size()) {
                            candidates.push_back(tree->order[ordinal_slot]);
                        }
                    }
                    continue;
                }
                if (node.left < tree->nodes.size() && top < stack.size()) {
                    stack[top++] = node.left;
                }
                if (node.right < tree->nodes.size() && top < stack.size()) {
                    stack[top++] = node.right;
                }
            }
            std::sort(candidates.begin(), candidates.end());
            for (const std::uint32_t segment : candidates) {
                test_segment(segment);
            }
        };

        if (!primitive->hasInstances()) {
            walk(world, std::numeric_limits<std::uint32_t>::max());
            continue;
        }
        const std::size_t instances = primitive->instanceCount();
        for (std::size_t instance = 0u; instance < instances; ++instance) {
            const std::optional<Mat4d> matrix = primitive->instanceMatrix(instance);
            if (matrix.has_value()) {
                walk(world * *matrix, static_cast<std::uint32_t>(instance));
            }
        }
    }
}

} // namespace

RayIntersectionResult RayIntersection::intersect(const vn::geom::spatial::Rayd& ray, const sptr<Geometry>& geometry, const Mat4d& world)
{
    RayIntersectionResult result;
    if (geometry == nullptr) {
        return result;
    }
    forEachTriangleHit(geometry, ray, world, HitPolicy::kNearest, [&](RayIntersectionResult hit) {
        if (hit.distance < result.distance) {
            result = std::move(hit);
        }
    });
    if (result.hit) {
        result.geometry = geometry;
    }
    return result;
}

std::vector<RayIntersectionResult> RayIntersection::intersect(const vn::geom::spatial::Rayd& ray, const sptr<Geometry>& geometry, const Mat4d& world, Mode mode)
{
    std::vector<RayIntersectionResult> results;
    if (geometry == nullptr) {
        return results;
    }
    if (mode == Mode::Nearest) {
        RayIntersectionResult r = intersect(ray, geometry, world);
        if (r.hit) {
            results.push_back(std::move(r));
        }
        return results;
    }
    forEachTriangleHit(geometry, ray, world, HitPolicy::kAll, [&](RayIntersectionResult hit) {
        RayIntersectionResult copy = std::move(hit);
        copy.geometry              = geometry;
        results.push_back(std::move(copy));
    });
    return results;
}

RayIntersectionResult RayIntersection::intersectScene(const vn::geom::spatial::Rayd& ray, rptr<Scene> scene, std::uint32_t layer_mask)
{
    RayIntersectionResult best;
    if (scene == nullptr) {
        return best;
    }
    // A HIDDEN SCENE IS NOT PICKED: the collection prunes the whole picture of a scene whose
    // `isVisible()` is false (Scene::collectDrawItems), so a query that ignored it would answer for content nobody
    // can see - a selection and a picture disagreeing about whether there is anything there at all. A ROOT THAT IS
    // NO LONGER A ROOT is the same empty picture (see Scene::hasRootedRoot), so the ray walks use the scene's own
    // root test rather than merely "a root pointer exists".
    if (!scene->isVisible()) {
        return best;
    }
    if (const sptr<Node> root = scene->root(); root != nullptr && root->parent() == nullptr) {
        detail::DerivedStreamCache*          cache = detail::sceneDerivedCache(*scene);
        const detail::ScopedDerivedStreamCache context(cache);
        walkPickableGeometry(
          root, Mat4d(), kDefaultLayer, layer_mask, scene->opacity(),
          [&](const Node& node, const Mat4d& world) { return nodeMayHitTriangleRay(node, world, ray); },
          [&](const sptr<Geometry>& geometry, const Mat4d& world) {
              forEachTriangleHit(
                geometry, ray, world, HitPolicy::kNearest,
                [&](RayIntersectionResult hit) {
                    if (hit.distance < best.distance) {
                        best = std::move(hit);
                    }
                },
                cache);
          });
    }
    return best;
}

std::vector<RayIntersectionResult> RayIntersection::intersectSceneAll(const vn::geom::spatial::Rayd& ray,
                                                                       rptr<Scene> scene, Mode mode,
                                                                       std::uint32_t layer_mask)
{
    std::vector<RayIntersectionResult> results;
    if (scene == nullptr) {
        return results;
    }
    // The same rule as the nearest-hit entry: a hidden scene or a root that is no longer a root has no picture to
    // answer about (see above).
    if (!scene->isVisible()) {
        return results;
    }
    if (const sptr<Node> root = scene->root(); root != nullptr && root->parent() == nullptr) {
        detail::DerivedStreamCache*          cache = detail::sceneDerivedCache(*scene);
        const detail::ScopedDerivedStreamCache context(cache);
        walkPickableGeometry(
          root, Mat4d(), kDefaultLayer, layer_mask, scene->opacity(),
          [&](const Node& node, const Mat4d& world) { return nodeMayHitTriangleRay(node, world, ray); },
          [&](const sptr<Geometry>& geometry, const Mat4d& world) {
              if (mode == Mode::Nearest) {
                  RayIntersectionResult best;
                  forEachTriangleHit(
                    geometry, ray, world, HitPolicy::kNearest,
                    [&](RayIntersectionResult hit) {
                        if (hit.distance < best.distance) {
                            best = std::move(hit);
                        }
                    },
                    cache);
                  if (best.hit) {
                      results.push_back(std::move(best));
                  }
                  return;
              }
              forEachTriangleHit(
                geometry, ray, world, HitPolicy::kAll,
                [&](RayIntersectionResult hit) { results.push_back(std::move(hit)); },
                cache);
          });
    }
    std::sort(results.begin(), results.end(),
              [](const RayIntersectionResult& lhs, const RayIntersectionResult& rhs) { return lhs.distance < rhs.distance; });
    return results;
}

LineIntersectionResult RayIntersection::intersectLine(const vn::geom::spatial::Rayd& ray,
                                                      const sptr<Geometry>&         geometry,
                                                      const Mat4d&                  world,
                                                      const LinePickTolerance&      tolerance)
{
    LineIntersectionResult result;
    if (geometry == nullptr) {
        return result;
    }
    forEachLineHit(geometry, ray, world, tolerance, [&](LineIntersectionResult hit) {
        if (hit.distance < result.distance) {
            result = std::move(hit);
        }
    });
    return result;
}

LineIntersectionResult RayIntersection::intersectSceneLine(const vn::geom::spatial::Rayd& ray,
                                                           rptr<Scene>                   scene,
                                                           const LinePickTolerance&      tolerance,
                                                           std::uint32_t                 layer_mask)
{
    LineIntersectionResult best;
    if (scene == nullptr || !scene->isVisible()) {
        return best;
    }
    if (const sptr<Node> root = scene->root(); root != nullptr && root->parent() == nullptr) {
        detail::DerivedStreamCache*          cache = detail::sceneDerivedCache(*scene);
        const detail::ScopedDerivedStreamCache context(cache);
        walkPickableGeometry(
          root, Mat4d(), kDefaultLayer, layer_mask, scene->opacity(),
          [&](const Node& node, const Mat4d& world) { return nodeMayHitLineRay(node, world, ray, tolerance); },
          [&](const sptr<Geometry>& geometry, const Mat4d& world) {
              forEachLineHit(
                geometry, ray, world, tolerance,
                [&](LineIntersectionResult hit) {
                    if (hit.distance < best.distance) {
                        best = std::move(hit);
                    }
                },
                cache);
          });
    }
    return best;
}

VN_GRAPHICS_NS_END
