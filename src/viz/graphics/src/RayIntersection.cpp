#include <vine/graphics/RayIntersection.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ShaderAbi.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector2.hpp>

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
 * @brief Computes the local AABB enclosing the given positions.
 *
 * @param positions Position array.
 * @return The bounding box (empty for an empty array).
 */
Aabbd boundsOfPositions(std::span<const vn::math::Vec3f> positions)
{
    Aabbd box = Aabbd::empty();
    for (const auto& p : positions) {
        box.expandBy(Vec3d(p.x, p.y, p.z));
    }
    return box;
}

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
void forEachTriangleHit(const sptr<Geometry>& geometry, const vn::geom::spatial::Rayd& ray, const Mat4d& world, HitPolicy policy, Visit&& visit)
{
    if (geometry == nullptr) {
        return;
    }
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
        const vn::geom::spatial::Bvh<double>* tree = geometry->bvh(index);
        if (tree == nullptr && geometry->triangleCount(index) >= kLazyPickTreeTriangleCount) {
            // LAZY DRAW TREE: opening a model builds no picking tree; the first pick that reaches a large draw pays
            // its build once, and later picks share the cached tree through Geometry::bvh().
            if (geometry->prepareBvh(index)) {
                tree = geometry->bvh(index);
            }
        }
        const auto tag = [&](RayIntersectionResult& hit, std::uint32_t instance) {
            hit.primitiveIndex = static_cast<std::uint32_t>(index);
            hit.geometry       = geometry;
            hit.instanceIndex  = instance;
        };
        if (!primitive->hasInstances()) {
            tests += traverseMesh(stream, tree, ray, world, policy, [&](const RayIntersectionResult& hit) {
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
            tests += traverseMesh(stream, tree, ray, world * *matrix, policy, [&](const RayIntersectionResult& hit) {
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
    if (tree == nullptr) {
        const Aabbd local_bounds = boundsOfPositions(stream.positions());
        if (local_bounds.isValid()) {
            vn::geom::spatial::RayHitd world_hit;
            if (!local_bounds.transformed(world).intersectWith(ray, world_hit)) {
                return walk; // the world-space box is the cheap rejection; the mesh itself is tested in local space
            }
        }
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
 * @brief Recursively keeps the closest hit of a ray over a node subtree.
 *
 * @param ray                The ray.
 * @param node               Node to traverse.
 * @param inherited_layers   Layers @p node inherits from its ancestors (kDefaultLayer at the top).
 * @param layer_mask         Layers this query picks (see Node::setLayers).
 * @param inherited_opacity  Opacity folded above @p node (Scene::opacity() at the top); a subtree that multiplies to
 *                           zero is not picked, exactly as it is not drawn.
 * @param best               Closest intersection found so far (in/out).
 */
void intersectNode(const vn::geom::spatial::Rayd& ray,
                   const sptr<Node>&             node,
                   std::uint32_t                 inherited_layers,
                   std::uint32_t                 layer_mask,
                   float                         inherited_opacity,
                   RayIntersectionResult&        best)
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
    if ((node->subtreeLayerUnion(inherited_layers) & layer_mask) == 0) {
        return; // no resolved layer in this subtree can match: skip it whole (see Node::subtreeLayerUnion)
    }
    const std::uint32_t layers = node->layers().value_or(inherited_layers);
    if (const sptr<Geometry> geometry = vn::dynamic_pointer_cast<Geometry>(node)) {
        // The content selection, taken at the drawn node like the collection walk (see
        // Scene::collectDrawItems): a container stands for structure, so it is never pruned.
        if ((layers & layer_mask) == 0) {
            return;
        }
        // Leaf geometry: test against its data placed by the ancestor
        // MatrixTransform chain.
        const Mat4d world = node->worldMatrix();
        forEachTriangleHit(geometry, ray, world, HitPolicy::kNearest, [&](RayIntersectionResult hit) {
            if (hit.distance < best.distance) {
                best = std::move(hit);
            }
        });
        return;
    }
    if (const auto* group = obj_cast<Group>(node.get())) {
        for (const auto& child : group->children()) {
            intersectNode(ray, child, layers, layer_mask, opacity, best);
        }
    }
}

/**
 * @brief Recursively collects the closest hit of each geometry in a subtree.
 *
 * @param ray              The ray.
 * @param node             Node to traverse.
 * @param inherited_layers Layers @p node inherits from its ancestors (kDefaultLayer at the top).
 * @param layer_mask       Layers this query picks (see Node::setLayers).
 * @param out              Output result list (one entry per geometry that was hit).
 */
void collectNodeNearest(const vn::geom::spatial::Rayd& ray,
                        const sptr<Node>&             node,
                        std::uint32_t                 inherited_layers,
                        std::uint32_t                 layer_mask,
                        float                         inherited_opacity,
                        std::vector<RayIntersectionResult>& out)
{
    if (node == nullptr || !node->isVisible()) {
        return;
    }
    const float opacity = inherited_opacity * node->opacity();
    if (opacity <= 0.0F) {
        return; // fully faded: neither drawn nor picked (see intersectNode)
    }
    if ((node->subtreeLayerUnion(inherited_layers) & layer_mask) == 0) {
        return;
    }
    const std::uint32_t layers = node->layers().value_or(inherited_layers);
    if (const sptr<Geometry> geometry = vn::dynamic_pointer_cast<Geometry>(node)) {
        // The content selection, taken at the drawn node like the collection walk (see
        // Scene::collectDrawItems): a container stands for structure, so it is never pruned.
        if ((layers & layer_mask) == 0) {
            return;
        }
        const Mat4d           world = node->worldMatrix();
        RayIntersectionResult best;
        forEachTriangleHit(geometry, ray, world, HitPolicy::kNearest, [&](RayIntersectionResult hit) {
            if (hit.distance < best.distance) {
                best = std::move(hit);
            }
        });
        if (best.hit) {
            out.push_back(std::move(best));
        }
        return;
    }
    if (const auto* group = obj_cast<Group>(node.get())) {
        for (const auto& child : group->children()) {
            collectNodeNearest(ray, child, layers, layer_mask, opacity, out);
        }
    }
}

/**
 * @brief Recursively collects every triangle hit over a node subtree.
 *
 * @param ray              The ray.
 * @param node             Node to traverse.
 * @param inherited_layers Layers @p node inherits from its ancestors (kDefaultLayer at the top).
 * @param layer_mask       Layers this query picks (see Node::setLayers).
 * @param out              Output result list (multiple entries per geometry possible).
 */
void collectNodeHits(const vn::geom::spatial::Rayd& ray,
                     const sptr<Node>&             node,
                     std::uint32_t                 inherited_layers,
                     std::uint32_t                 layer_mask,
                     float                         inherited_opacity,
                     std::vector<RayIntersectionResult>& out)
{
    if (node == nullptr || !node->isVisible()) {
        return;
    }
    const float opacity = inherited_opacity * node->opacity();
    if (opacity <= 0.0F) {
        return; // fully faded: neither drawn nor picked (see intersectNode)
    }
    if ((node->subtreeLayerUnion(inherited_layers) & layer_mask) == 0) {
        return;
    }
    const std::uint32_t layers = node->layers().value_or(inherited_layers);
    if (const sptr<Geometry> geometry = vn::dynamic_pointer_cast<Geometry>(node)) {
        // The content selection, taken at the drawn node like the collection walk (see
        // Scene::collectDrawItems): a container stands for structure, so it is never pruned.
        if ((layers & layer_mask) == 0) {
            return;
        }
        const Mat4d world = node->worldMatrix();
        forEachTriangleHit(geometry, ray, world, HitPolicy::kAll, [&](RayIntersectionResult hit) {
            RayIntersectionResult copy = std::move(hit);
            out.push_back(std::move(copy));
        });
        return;
    }
    if (const auto* group = obj_cast<Group>(node.get())) {
        for (const auto& child : group->children()) {
            collectNodeHits(ray, child, layers, layer_mask, opacity, out);
        }
    }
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
 * @brief Applies only the linear part of @p m to @p v (a direction, not a point).
 *
 * @param m Affine transform matrix.
 * @param v Direction vector.
 * @return Rotated/scaled direction in the matrix's target space.
 */
Vec3d transformDirection(const Mat4d& m, const Vec3d& v)
{
    return Vec3d(m.element(0, 0) * v.x + m.element(0, 1) * v.y + m.element(0, 2) * v.z,
                 m.element(1, 0) * v.x + m.element(1, 1) * v.y + m.element(1, 2) * v.z,
                 m.element(2, 0) * v.x + m.element(2, 1) * v.y + m.element(2, 2) * v.z);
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
 * @brief Rejects a line geometry whose transformed local bounds cannot contain a hit under @p tolerance.
 *
 * @details
 * - Conservative bounding-sphere test: for any point P inside the box, its closest ray parameter is at most
 *   `t_c + R` and its distance to the ray is at least `d - R`, where `C` is the box center, `R` its half-diagonal,
 *   `d` the ray-to-C distance and `t_c` the clamped projection of `C - ray.origin` onto the unit ray direction.
 */
bool lineBoundsMayHit(const Aabbd& local_bounds,
                      const Mat4d& placement,
                      const vn::geom::spatial::Rayd& ray,
                      const LinePickTolerance& tolerance)
{
    if (!local_bounds.isValid()) {
        return true;
    }
    const Aabbd world_bounds = local_bounds.transformed(placement);
    if (!world_bounds.isValid()) {
        return true;
    }
    const vn::math::Point3d center_point = world_bounds.center();
    const auto              size         = world_bounds.size();
    const Vec3d             center(center_point.x, center_point.y, center_point.z);
    const Vec3d             origin(ray.origin.x, ray.origin.y, ray.origin.z);
    const Vec3d             direction(ray.direction.x, ray.direction.y, ray.direction.z);
    const double            radius = 0.5 * std::sqrt(size.x * size.x + size.y * size.y + size.z * size.z);
    const Vec3d             to_center = center - origin;
    const double            t_center  = std::max(0.0, to_center.dot(direction));
    const double            distance  = (to_center - direction * t_center).length();
    return distance <= radius + tolerance.radiusAt(t_center + radius);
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
 * - The geometry's cached local bounds give a conservative world-space bounding-sphere rejection before any
 *   segment is read, which keeps chunks far from the pointer out of the walk (spatial chunking makes those boxes
 *   tight).
 *
 * @param geometry  Geometry to intersect.
 * @param ray       World-space ray.
 * @param world     World matrix of the geometry.
 * @param tolerance Screen-derived world tolerance.
 * @param visit     Called for every hit (receives it by value, already tagged).
 */
template <typename Visit>
void forEachLineHit(const sptr<Geometry>&       geometry,
                    const vn::geom::spatial::Rayd& ray,
                    const Mat4d&                world,
                    const LinePickTolerance&    tolerance,
                    Visit&&                     visit)
{
    if (geometry == nullptr) {
        return;
    }
    const AttributeChannel* positions = geometry->buffer(attributeLocation(VertexAttribute::Position));
    if (positions == nullptr || positions->components < 3u || positions->empty()) {
        return;
    }
    const Aabbd local_bounds = geometry->localBounds();

    const auto read_position = [&](std::size_t vertex) -> Vec3d {
        if (positions->components == 3u) {
            const vn::math::Vec3f p = positions->vec3View()[vertex];
            return Vec3d(p.x, p.y, p.z);
        }
        const std::array<float, 3> p = positions->xyz(vertex);
        return Vec3d(p[0], p[1], p[2]);
    };

    for (std::size_t primitive_index = 0u; primitive_index < geometry->primitiveCount(); ++primitive_index) {
        const Primitive* primitive = geometry->primitive(primitive_index);
        if (primitive == nullptr ||
            (primitive->topology != Topology::Lines && primitive->topology != Topology::LineStrip)) {
            continue;
        }
        const std::span<const std::uint32_t> indices = primitive->indices.span();
        const std::size_t                    corners = indices.empty() ? positions->vertexCount() : indices.size();
        const std::size_t segment_count = primitive->topology == Topology::Lines
                                            ? corners / 2u
                                            : (corners >= 2u ? corners - 1u : 0u);
        if (segment_count == 0u) {
            continue;
        }
        const auto resolve = [&](std::size_t slot, std::uint32_t& out) -> bool {
            const std::size_t index = indices.empty() ? slot : static_cast<std::size_t>(indices[slot]);
            if (index >= positions->vertexCount()) {
                return false;
            }
            out = static_cast<std::uint32_t>(index);
            return true;
        };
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
            if (!lineBoundsMayHit(local_bounds, placement, ray, tolerance)) {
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

            for (std::size_t segment = 0u; segment < segment_count; ++segment) {
                std::uint32_t first  = 0;
                std::uint32_t second = 0;
                if (primitive->topology == Topology::Lines) {
                    if (!resolve(segment * 2u, first) || !resolve(segment * 2u + 1u, second)) {
                        continue;
                    }
                }
                else if (!resolve(segment, first) || !resolve(segment + 1u, second)) {
                    continue;
                }
                const Vec3d local_a = read_position(first);
                const Vec3d local_b = read_position(second);
                if (metric.conformal) {
                    double ray_distance = 0.0;
                    Vec3d  local_point;
                    const double local_distance =
                      closestLocalRaySegment(local_origin, local_dir, dir_len_sq, local_a, local_b, ray_distance,
                                             local_point);
                    if (local_distance * metric.scale > tolerance.radiusAt(ray_distance)) {
                        continue;
                    }
                    const Vec3d point = toWorld(placement, local_point.x, local_point.y, local_point.z);
                    emit(instance, segment, point, ray_distance);
                    continue;
                }
                const Vec3d a = toWorld(placement, local_a.x, local_a.y, local_a.z);
                const Vec3d b = toWorld(placement, local_b.x, local_b.y, local_b.z);
                double      ray_distance = 0.0;
                Vec3d       point;
                const double distance = closestRaySegment(ray, a, b, ray_distance, point);
                if (distance > tolerance.radiusAt(ray_distance)) {
                    continue;
                }
                emit(instance, segment, point, ray_distance);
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

/**
 * @brief Recursively keeps the closest line hit of a ray over a node subtree.
 *
 * @param ray                The ray.
 * @param node               Node to traverse.
 * @param inherited_layers   Layers @p node inherits from its ancestors (kDefaultLayer at the top).
 * @param layer_mask         Layers this query picks.
 * @param inherited_opacity  Opacity folded above @p node.
 * @param tolerance          Screen-derived world tolerance.
 * @param best               Closest line intersection found so far (in/out).
 */
void intersectLineNode(const vn::geom::spatial::Rayd& ray,
                       const sptr<Node>&              node,
                       std::uint32_t                  inherited_layers,
                       std::uint32_t                  layer_mask,
                       float                          inherited_opacity,
                       const LinePickTolerance&       tolerance,
                       LineIntersectionResult&        best)
{
    if (node == nullptr || !node->isVisible()) {
        return;
    }
    const float opacity = inherited_opacity * node->opacity();
    if (opacity <= 0.0F) {
        return;
    }
    if ((node->subtreeLayerUnion(inherited_layers) & layer_mask) == 0) {
        return;
    }
    const std::uint32_t layers = node->layers().value_or(inherited_layers);
    if (const sptr<Geometry> geometry = vn::dynamic_pointer_cast<Geometry>(node)) {
        if ((layers & layer_mask) == 0) {
            return;
        }
        const Mat4d world = node->worldMatrix();
        forEachLineHit(geometry, ray, world, tolerance, [&](LineIntersectionResult hit) {
            if (hit.distance < best.distance) {
                best = std::move(hit);
            }
        });
        return;
    }
    if (const auto* group = obj_cast<Group>(node.get())) {
        for (const auto& child : group->children()) {
            intersectLineNode(ray, child, layers, layer_mask, opacity, tolerance, best);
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
        intersectNode(ray, root, kDefaultLayer, layer_mask, scene->opacity(), best);
    }
    return best;
}

std::vector<RayIntersectionResult> RayIntersection::intersectSceneAll(const vn::geom::spatial::Rayd& ray, rptr<Scene> scene, Mode mode, std::uint32_t layer_mask)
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
        if (mode == Mode::Nearest) {
            collectNodeNearest(ray, root, kDefaultLayer, layer_mask, scene->opacity(), results);
        }
        else {
            collectNodeHits(ray, root, kDefaultLayer, layer_mask, scene->opacity(), results);
        }
    }
    std::sort(results.begin(), results.end(), [](const RayIntersectionResult& lhs, const RayIntersectionResult& rhs) { return lhs.distance < rhs.distance; });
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
        intersectLineNode(ray, root, kDefaultLayer, layer_mask, scene->opacity(), tolerance, best);
    }
    return best;
}

VN_GRAPHICS_NS_END
