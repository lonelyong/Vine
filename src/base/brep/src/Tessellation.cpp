#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Topology.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#include <cstdint>
#include <exception>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(VN_BREP_HAS_OCCT)
#    include <BRepAdaptor_Curve.hxx>
#    include <BRepMesh_IncrementalMesh.hxx>
#    include <BRepTools.hxx>
#    include <BRep_Tool.hxx>
#    include <GCPnts_TangentialDeflection.hxx>
#    include <GeomLib.hxx>
#    include <Geom_Surface.hxx>
#    include <IMeshTools_Parameters.hxx>
#    include <Message_ProgressIndicator.hxx>
#    include <Poly_PolygonOnTriangulation.hxx>
#    include <Poly_Triangulation.hxx>
#    include <Poly_Triangle.hxx>
#    include <Precision.hxx>
#    include <Standard_Failure.hxx>
#    include <TopAbs_Orientation.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopoDS.hxx>
#    include <TopoDS_Edge.hxx>
#    include <TopoDS_Face.hxx>
#    include <TopoDS_Shape.hxx>
#    include <gp_Dir.hxx>
#    include <gp_Pnt.hxx>
#    include <gp_Trsf.hxx>
#    include <gp_XYZ.hxx>
#endif

#include <vine/ThreadPool.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/progress/ProgressScope.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "FaceSanitizer.hpp"
#include "FaceTessellation.hpp"
#include "TopologyOrder.hpp"

VN_BREP_NS_BEGIN

namespace
{

/// Triangles one face chunk may hold before a new chunk starts; a display-model policy value tuned by measurement.
constexpr std::uint32_t kFaceChunkTriangleBudget = 65536u;

/// Line segments one edge chunk may hold before a new chunk starts; the edge counterpart of the face budget.
constexpr std::uint32_t kEdgeChunkSegmentBudget = 65536u;

/// Elements one extraction task handles; keeps task count bounded while still spreading large chunks across workers.
constexpr std::size_t kExtractionElementsPerTask = 128u;

} // namespace

#if defined(VN_BREP_HAS_OCCT)

namespace {

using detail::FaceChunkBuild;
using detail::FacePlacement;

/**
 * @brief Serializes OCCT tessellation across threads.
 *
 * @details
 * - `BRepMesh_IncrementalMesh` writes and clears triangulations attached to the shape's `TopoDS_TShape`s (and
 *   therefore shared faces/edges); extraction reads those triangulations until the body result has been copied out.
 *   Two concurrent meshes of one source shape, or of shapes sharing subshapes, would race on that hidden mutable
 *   state, so the OCCT mesh + extraction section is serialized even though the source `Body` is immutable.
 * - The cache's own mutex deliberately stays outside this lock: it guards only derived-table bookkeeping.
 */
std::mutex& occtTessellationMutex()
{
    static std::mutex mutex;
    return mutex;
}

/**
 * @brief Bridges OpenCASCADE's progress indicator to a Vine progress scope for the mesher.
 *
 * @details
 * - `Show()` adopts OCCT's position delta into @p stage; `Show()` runs under OCCT's own indicator lock, so the scope
 *   sees one call at a time. `UserBreak()` forwards the stage's cancellation and may be polled concurrently.
 */
class OcctProgress final : public Message_ProgressIndicator {
  public:
    explicit OcctProgress(vn::progress::ProgressScope& stage) noexcept
      : stage_(stage)
    {}

  protected:
    void Show(const Message_ProgressScope& theScope, const bool isForce) override
    {
        (void)theScope;
        (void)isForce;
        const double position = GetPosition();
        const double delta    = position - reported_;
        if (delta > 0.0) {
            reported_ = position;
            (void)stage_.next(delta);
        }
    }

    bool UserBreak() override
    {
        return stage_.isCancelled();
    }

  private:
    vn::progress::ProgressScope& stage_;
    double                       reported_{ 0.0 };
};

/**
 * @brief Runs OCCT's incremental mesher over the solid with the options' tolerances.
 *
 * @param solid   Solid to mesh; borrowed.
 * @param options Deflection and angular tolerance.
 * @param stage   Progress/cancellation scope for this mesher call.
 */
void runMesher(const TopoDS_Shape& solid, const TessellationOptions& options, vn::progress::ProgressScope& stage)
{
    // A STEP file may carry a triangulation of its own (for example an AP242 tessellated representation), and
    // BRepMesh_IncrementalMesh reuses an attached triangulation whose deflection looks adequate even when the
    // requested angle or normals differ. Drop it so the mesher always rebuilds from the exact geometry and the
    // requested options; the viewer's normals then come from the true faces rather than the file's cached mesh.
    BRepTools::Clean(solid, true);

    IMeshTools_Parameters parameters;
    parameters.Deflection           = options.deflection;
    parameters.Angle                = options.angle;
    parameters.InParallel           = true;
    parameters.Relative             = false; // the option is an absolute length, not a fraction of the face
    parameters.InternalVerticesMode = true;
    parameters.CleanModel           = true;
    // OCCT derives MinSize as 0.1 * Deflection when it is unset. That floor is an edge length in model units, so a
    // small feature compared with the linear deflection stops refining at its four-point minimum and breaks the
    // angular deflection contract; keep the numerical floor at tolerance scale so the angle still controls the mesh.
    parameters.MinSize = Precision::Confusion();

    BRepMesh_IncrementalMesh mesher;
    mesher.ChangeParameters() = parameters;
    mesher.SetShape(solid);
    OcctProgress indicator(stage);
    mesher.Perform(indicator.Start());
}

/**
 * @brief Runs task indices [0, @p task_count) across the process-wide pool, failing fast and draining every task.
 *
 * @details
 * - The first task that throws marks the run failed: tasks that have not started return without doing any work,
 *   while the ones already running finish. The first exception is rethrown once every enqueued task has joined.
 * - Every queued callable borrows caller locals (result slots, chunk buffers), so the helper never leaves the frame
 *   while a queued task can still write into them.
 *
 * @tparam Task Callable accepting one task index; concurrent calls write disjoint results.
 * @param task_count    Number of tasks to enqueue.
 * @param task          Work executed for one task index.
 * @param cancel_scope  Optional progress scope whose cancellation skips queued tasks; borrowed.
 */
template <typename Task>
void runExtractionTasks(std::size_t task_count, Task&& task,
                        const vn::progress::ProgressScope* cancel_scope = nullptr)
{
    if (task_count == 0u) {
        return;
    }

    std::atomic<bool>              failed{ false };
    vn::ThreadPool&                pool = vn::ThreadPool::defaultPool();
    std::vector<std::future<void>> tasks;
    tasks.reserve(task_count);

    std::exception_ptr failure;
    try {
        for (std::size_t task_index = 0u; task_index < task_count; ++task_index) {
            tasks.push_back(pool.enqueue([&task, &failed, cancel_scope, task_index]() {
                if (failed.load(std::memory_order_acquire) ||
                    (cancel_scope != nullptr && cancel_scope->isCancelled())) {
                    return;
                }
                try {
                    task(task_index);
                }
                catch (...) {
                    failed.store(true, std::memory_order_release);
                    throw;
                }
            }));
        }
    }
    catch (...) {
        // A refusal (a stopped pool) leaves the already-queued tasks running: they are drained below.
        failed.store(true, std::memory_order_release);
        failure = std::current_exception();
    }

    for (std::future<void>& running : tasks) {
        try {
            running.get();
        }
        catch (...) {
            if (failure == nullptr) {
                failure = std::current_exception();
            }
        }
    }
    if (failure != nullptr) {
        std::rethrow_exception(failure);
    }
}

/**
 * @brief Extracts every face's block, grouped into bounded ranges of faces on the process-wide pool.
 *
 * @details
 * - OCCT meshes the faces in parallel (`IMeshTools_Parameters::InParallel`), but the extraction that follows is ours.
 *   After `Perform()` the triangulations are attached to the read-only shape, so face ranges are independent tasks.
 * - Results land in per-face slots and are compacted in face order, so the blocks and their order match a serial walk.
 * - One extraction scratch is reused across the faces of a task; only the face's own block moves into its slot.
 *
 * @param faces           Faces of the meshed shape, in face order.
 * @param compute_normals Whether one normal per vertex is produced.
 * @param deflection      Linear deflection the mesh was produced with, in model units.
 * @return One block per face that produced triangles, in the order of @p faces.
 */
std::vector<detail::FaceTriangulation> extractFaceBlocks(const std::vector<TopoDS_Face>& faces, bool compute_normals,
                                                          const double deflection,
                                                          const vn::progress::ProgressScope* cancel_scope = nullptr)
{
    std::vector<std::optional<detail::FaceTriangulation>> slots(faces.size());
    const std::size_t task_count = (faces.size() + kExtractionElementsPerTask - 1u) / kExtractionElementsPerTask;
    runExtractionTasks(
        task_count,
        [&](const std::size_t task_index) {
            const std::size_t             begin = task_index * kExtractionElementsPerTask;
            const std::size_t             end   = std::min(begin + kExtractionElementsPerTask, faces.size());
            detail::FaceExtractionScratch scratch;
            for (std::size_t face_index = begin; face_index < end; ++face_index) {
                if (cancel_scope != nullptr && cancel_scope->isCancelled()) {
                    return;
                }
                if (detail::extractFaceInto(faces[face_index], compute_normals, deflection, scratch)) {
                    slots[face_index] = std::move(scratch.block);
                }
            }
        },
        cancel_scope);

    std::vector<detail::FaceTriangulation> blocks;
    blocks.reserve(faces.size());
    for (std::optional<detail::FaceTriangulation>& slot : slots) {
        if (slot.has_value()) {
            blocks.push_back(std::move(*slot));
        }
    }
    return blocks;
}

/**
 * @brief One edge's slice in its extraction task's point pool, in the solid's own space.
 */
struct EdgeRange {
    std::uint32_t            first{ 0 }; ///< First point offset in the task pool.
    std::uint32_t            count{ 0 }; ///< Point count; below two means no segment.
    vn::geom::spatial::Aabbf bounds{ vn::geom::spatial::Aabbf::empty() };
};

/**
 * @brief Extracted edge polylines stored in one flat point pool per extraction task.
 *
 * @details
 * - Points live in `task_points[edge_index / kExtractionElementsPerTask]` and each edge only stores its slice in
 *   `ranges[edge_index]`. One reused pool per parallel task removes the per-edge vector allocation a large edge set
 *   would otherwise pay during opening.
 */
struct EdgeExtraction {
    std::vector<std::vector<vn::math::Vec3f>> task_points;
    std::vector<EdgeRange>                    ranges;
};

/**
 * @brief Appends one edge's polyline from the triangulation of an adjacent face to @p points.
 *
 * @details
 * - The mesher stores each edge's boundary polygon as node indices into one adjacent face's triangulation
 *   (`Poly_PolygonOnTriangulation`); resolving those nodes through the same triangulation and location gives the
 *   exact polyline the rendered face boundary uses, so edge overlay geometry cannot drift from the face mesh.
 * - Returns false without appending when the edge has no polygon on a triangulation (for example a free edge),
 *   letting the caller fall back to curve discretization.
 *
 * @param edge   Edge whose mesh-boundary polyline is requested.
 * @param points Task point pool receiving the polyline at its end.
 * @param bounds Bounds accumulated over the appended points.
 * @return true when a mesh-boundary polyline with at least two points was appended.
 */
[[nodiscard]] bool appendEdgePolylineFromFaceMesh(const TopoDS_Edge& edge, std::vector<vn::math::Vec3f>& points,
                                                  vn::geom::spatial::Aabbf& bounds)
{
    Handle(Poly_PolygonOnTriangulation) polygon;
    Handle(Poly_Triangulation)          triangulation;
    TopLoc_Location                     location;
    BRep_Tool::PolygonOnTriangulation(edge, polygon, triangulation, location);
    if (polygon.IsNull() || triangulation.IsNull() || polygon->NbNodes() < 2) {
        return false;
    }

    points.reserve(points.size() + static_cast<std::size_t>(polygon->NbNodes()));
    for (int node_index = 1; node_index <= polygon->NbNodes(); ++node_index) {
        gp_Pnt point = triangulation->Node(polygon->Node(node_index));
        point.Transform(location.Transformation());
        const vn::math::Vec3f placed(static_cast<float>(point.X()), static_cast<float>(point.Y()),
                                     static_cast<float>(point.Z()));
        points.push_back(placed);
        bounds.expandBy(placed);
    }
    return true;
}

/**
 * @brief Appends one edge's discretized polyline to @p points, preferring the face mesh boundary when faces exist.
 *
 * @details
 * - A degenerate edge has no drawable geometry and appends nothing. When @p use_face_mesh is true, the edge's
 *   polygon on an adjacent face triangulation is copied directly, so the line overlay lies on the same boundary as
 *   the rendered face. Otherwise, and for a free edge without a face polygon, the curve is sampled with the options'
 *   linear deflection; the curve adaptor applies the edge's location, so points are in the solid's coordinate space
 *   in both paths.
 * - A failed extraction restores @p points and @p bounds to their state at entry.
 *
 * @param edge          Edge to discretize.
 * @param options       Deflection and angular tolerance for the curve fallback.
 * @param use_face_mesh Whether the current tessellation run meshed faces whose triangulations hold edge polygons.
 * @param points        Task point pool receiving the polyline at its end.
 * @param bounds        Receives the polyline's bounds on success.
 * @return true when at least two points were appended.
 */
[[nodiscard]] bool appendEdgePolyline(const TopoDS_Edge& edge, const TessellationOptions& options, bool use_face_mesh,
                                      std::vector<vn::math::Vec3f>& points, vn::geom::spatial::Aabbf& bounds)
{
    bounds = vn::geom::spatial::Aabbf::empty();
    if (BRep_Tool::Degenerated(edge)) {
        return false;
    }
    const std::size_t begin = points.size();
    if (use_face_mesh) {
        try {
            if (appendEdgePolylineFromFaceMesh(edge, points, bounds)) {
                if (points.size() >= begin + 2u) {
                    return true;
                }
                points.resize(begin);
                bounds = vn::geom::spatial::Aabbf::empty();
            }
        }
        catch (const Standard_Failure&) {
            points.resize(begin);
            bounds = vn::geom::spatial::Aabbf::empty();
        }
    }

    try {
        BRepAdaptor_Curve            curve(edge);
        GCPnts_TangentialDeflection distribution(curve, options.angle, options.deflection);
        if (distribution.NbPoints() < 2) {
            points.resize(begin);
            return false;
        }
        points.reserve(points.size() + static_cast<std::size_t>(distribution.NbPoints()));
        for (int point_index = 1; point_index <= distribution.NbPoints(); ++point_index) {
            const gp_Pnt          point = distribution.Value(point_index);
            const vn::math::Vec3f placed(static_cast<float>(point.X()), static_cast<float>(point.Y()),
                                         static_cast<float>(point.Z()));
            points.push_back(placed);
            bounds.expandBy(placed);
        }
        return true;
    }
    catch (const Standard_Failure&) {
        points.resize(begin);
        bounds = vn::geom::spatial::Aabbf::empty();
        return false;
    }
}

/**
 * @brief Discretizes every edge concurrently in bounded ranges into per-task point pools.
 *
 * @param edges         Edges of the shape, in edge order.
 * @param options       Deflection and normal options.
 * @param use_face_mesh Whether the current tessellation run meshed faces whose triangulations hold edge polygons.
 * @return Per-edge ranges and the task pools holding their points.
 */
EdgeExtraction extractEdgePolylines(const std::vector<TopoDS_Edge>& edges,
                                    const TessellationOptions&      options,
                                    bool                            use_face_mesh,
                                    const vn::progress::ProgressScope* cancel_scope = nullptr)
{
    EdgeExtraction extraction;
    extraction.ranges.resize(edges.size());
    const std::size_t task_count = (edges.size() + kExtractionElementsPerTask - 1u) / kExtractionElementsPerTask;
    extraction.task_points.resize(task_count);
    runExtractionTasks(task_count, [&](const std::size_t task_index) {
        const std::size_t          begin = task_index * kExtractionElementsPerTask;
        const std::size_t          end   = std::min(begin + kExtractionElementsPerTask, edges.size());
        std::vector<vn::math::Vec3f>& points = extraction.task_points[task_index];
        for (std::size_t edge_index = begin; edge_index < end; ++edge_index) {
            if (cancel_scope != nullptr && cancel_scope->isCancelled()) {
                return;
            }
            const std::size_t first = points.size();
            vn::geom::spatial::Aabbf bounds;
            if (!appendEdgePolyline(edges[edge_index], options, use_face_mesh, points, bounds)) {
                continue;
            }
            extraction.ranges[edge_index] = EdgeRange{
                static_cast<std::uint32_t>(first),
                static_cast<std::uint32_t>(points.size() - first),
                bounds,
            };
        }
    }, cancel_scope);
    return extraction;
}

/**
 * @brief Computes a unit normal per vertex for a line chunk.
 *
 * @details
 * - A line has no face normal. Each vertex takes a unit vector perpendicular to its first incident segment's direction
 *   (the direction crossed with a stable up axis), falling back to +Z when the segment is absent or parallel to the
 *   axis. The built-in forward vertex stage reads location 1 unconditionally, so a line chunk still carries a
 *   well-formed normal channel when normals were requested.
 *
 * @param positions Chunk positions.
 * @param indices   Chunk vertex index pairs.
 * @return One unit normal per position.
 */
[[nodiscard]] vn::models::Vec3fArray lineNormals(std::span<const vn::math::Vec3f> positions, std::span<const std::uint32_t> indices)
{
    vn::models::Vec3fArray normals(positions.size(), vn::math::Vec3f(0.0f, 0.0f, 1.0f));
    std::vector<bool>      assigned(positions.size(), false);
    for (std::size_t pair = 0u; pair + 1u < indices.size(); pair += 2u) {
        const std::uint32_t a = indices[pair];
        const std::uint32_t b = indices[pair + 1u];
        if (a >= positions.size() || b >= positions.size()) {
            continue;
        }
        const vn::math::Vec3f tangent = positions[b] - positions[a];
        if (tangent.x == 0.0f && tangent.y == 0.0f && tangent.z == 0.0f) {
            continue;
        }
        const vn::math::Vec3f up = std::abs(tangent.z) < 0.9f ? vn::math::Vec3f(0.0f, 0.0f, 1.0f) : vn::math::Vec3f(1.0f, 0.0f, 0.0f);
        const vn::math::Vec3f normal = tangent.cross(up).normalized();
        for (const std::uint32_t vertex : { a, b }) {
            if (!assigned[vertex]) {
                normals[vertex] = normal;
                assigned[vertex]  = true;
            }
        }
    }
    return normals;
}

/**
 * @brief Spreads 21 bits of @p value into every third bit of a 64-bit Morton code.
 *
 * @param value 21-bit coordinate.
 * @return Bit-interleaved contribution for one axis.
 */
std::uint64_t spreadMortonBits(std::uint32_t value)
{
    std::uint64_t spread = 0u;
    for (int bit = 0; bit < 21; ++bit) {
        spread |= static_cast<std::uint64_t>((value >> bit) & 1u) << (3 * bit);
    }
    return spread;
}

/**
 * @brief Returns @p candidates ordered by the Morton code of their AABB centers.
 *
 * @details
 * - Chunk budgets bound triangle/segment counts; spatial order bounds how much of the model one chunk spans.
 *   Grouping neighboring demands first makes each chunk's AABB a local box, so frustum culling, the per-draw BVH
 *   and line-pick bounds rejection can reject whole chunks instead of every chunk covering the body.
 * - The order is deterministic: Morton code ascending, then original element index. Elements whose bounds are
 *   absent are left at the end in index order (callers filter them out before calling).
 *
 * @param candidates Element indices to sort.
 * @param bounds     Element bounds indexed by element index; invalid bounds sort after valid ones.
 * @return Sorted element indices; same size as @p candidates.
 */
std::vector<std::uint32_t> spatialElementOrder(const std::vector<std::uint32_t>& candidates,
                                               const std::vector<vn::geom::spatial::Aabbf>& bounds)
{
    vn::geom::spatial::Aabbf global = vn::geom::spatial::Aabbf::empty();
    for (const std::uint32_t index : candidates) {
        if (index < bounds.size() && bounds[index].isValid()) {
            global.expandBy(bounds[index]);
        }
    }
    if (!global.isValid()) {
        return candidates;
    }
    const vn::math::Point3f minimum = global.min();
    const vn::math::Point3f maximum = global.max();
    const double extent_x = static_cast<double>(maximum.x) - static_cast<double>(minimum.x);
    const double extent_y = static_cast<double>(maximum.y) - static_cast<double>(minimum.y);
    const double extent_z = static_cast<double>(maximum.z) - static_cast<double>(minimum.z);
    constexpr double kQuantizationMax = static_cast<double>((1u << 21) - 1u);

    struct Keyed {
        std::uint64_t code{ 0 };
        std::uint32_t index{ 0 };
        bool          valid{ false };
    };
    std::vector<Keyed> keyed;
    keyed.reserve(candidates.size());
    for (const std::uint32_t index : candidates) {
        Keyed entry;
        entry.index = index;
        if (index < bounds.size() && bounds[index].isValid()) {
            const vn::math::Point3f center = bounds[index].center();
            const auto quantize = [&](const float value, const float start, const double extent) {
                if (!(extent > 0.0)) {
                    return std::uint32_t{ 0 };
                }
                const double normalized =
                  std::clamp((static_cast<double>(value) - static_cast<double>(start)) / extent, 0.0, 1.0);
                return static_cast<std::uint32_t>(normalized * kQuantizationMax);
            };
            const std::uint64_t x = spreadMortonBits(quantize(center.x, minimum.x, extent_x));
            const std::uint64_t y = spreadMortonBits(quantize(center.y, minimum.y, extent_y));
            const std::uint64_t z = spreadMortonBits(quantize(center.z, minimum.z, extent_z));
            entry.code  = x | (y << 1) | (z << 2);
            entry.valid = true;
        }
        keyed.push_back(entry);
    }
    std::sort(keyed.begin(), keyed.end(), [](const Keyed& left, const Keyed& right) {
        if (left.valid != right.valid) {
            return left.valid;
        }
        if (left.valid && left.code != right.code) {
            return left.code < right.code;
        }
        return left.index < right.index;
    });
    std::vector<std::uint32_t> order;
    order.reserve(keyed.size());
    for (const Keyed& entry : keyed) {
        order.push_back(entry.index);
    }
    return order;
}

/**
 * @brief Runs one chunked-extraction task over positions [@p begin, @p end) of @p chunk.
 *
 * @details
 * - The face was sanitized once in the sizing pass under the same body lock; this fill trusts it and writes directly
 *   into the pre-sized chunk buffers at each face's placement offsets. Only the per-task normal-accumulation scratch
 *   remains. A planned/actual node or triangle count mismatch sets @p fill_failed so the body extraction fails
 *   instead of leaving zero-filled triangles in a chunk.
 *
 * @param faces          Solid faces in face order.
 * @param chunk          Chunk being filled; its vectors are pre-sized.
 * @param placements     Per-face landing coordinates.
 * @param face_bounds    Per-face bounds measured while planning the chunks; span bounds reuse them.
 * @param compute_normals Whether normals are produced.
 * @param begin          First face-slot position in the chunk.
 * @param end            One past the last face-slot position.
 * @param fill_failed    Shared failure flag set when a face no longer matches its plan.
 * @param cancel_scope   Optional cancellation scope polled between faces.
 */
void fillFaceChunkRange(const std::vector<TopoDS_Face>&              faces,
                        FaceChunkBuild&                              chunk,
                        const std::vector<FacePlacement>&            placements,
                        const std::vector<vn::geom::spatial::Aabbf>& face_bounds,
                        bool                                         compute_normals,
                        std::size_t                                  begin,
                        std::size_t                                  end,
                        std::atomic<bool>&                           fill_failed,
                        const vn::progress::ProgressScope*           cancel_scope = nullptr)
{
    std::vector<gp_XYZ> incident;
    for (std::size_t slot = begin; slot < end; ++slot) {
        if (fill_failed.load(std::memory_order_acquire) || (cancel_scope != nullptr && cancel_scope->isCancelled())) {
            return;
        }
        const std::uint32_t face_index = chunk.face_indices[slot];
        const FacePlacement& placement = placements[face_index];
        if (!detail::fillFaceChunkSlot(faces[face_index], compute_normals, chunk, placement, incident)) {
            fill_failed.store(true, std::memory_order_release);
            return;
        }

        ElementSpan span;
        span.entry         = placement.chunk_index;
        span.first_ordinal = placement.first_triangle;
        span.count         = placement.triangle_count;
        span.bounds        = face_bounds[face_index];
        chunk.spans[slot]  = span;
    }
}

/**
 * @brief One body's tessellated entries and local topology map.
 *
 * @details
 * - The map's spans name entries `0..entries.size()-1` of this body's own projection. A projection that places the
 *   body at model entry base zero can share the immutable map directly; another base copies and rebases the records
 *   into the paired `TopologyMap`.
 */
struct BodyTessellation {
    std::vector<vn::models::Model::Entry> entries;
    vn::sptr<const TopologyMap>           topology_map;
};

/**
 * @brief Materializes a body's local element records for one projection whose entry base is nonzero.
 *
 * @param records    Body-local face or edge records; borrowed.
 * @param entry_base First model entry index of this body in the assembly projection.
 * @return A copy with every present `ElementSpan::entry` shifted by @p entry_base.
 */
std::vector<ElementRecord> rebaseBodyRecords(const std::vector<ElementRecord>& records, const std::uint32_t entry_base)
{
    std::vector<ElementRecord> rebased;
    rebased.reserve(records.size());
    for (const ElementRecord& record : records) {
        rebased.emplace_back(record);
        if (rebased.back().span.has_value()) {
            rebased.back().span->entry += entry_base;
        }
    }
    return rebased;
}

/**
 * @brief Tessellates one body shape into ordinary chunk entries and local element records.
 *
 * @details
 * - This is the body-level worker shared by the single-body and assembly projections. Records carry local entry
 *   indices; an assembly projection offsets them when it appends the body's entries to its shared model.
 *
 * @param solid   Body shape to tessellate; borrowed.
 * @param options Deflection, angle, normal and face/edge selection options.
 * @param out     Receives the body's entries and face/edge records on success.
 * @return true when the shape was valid and tessellation ran; false on a backend/input failure.
 */
bool tessellateShapeBody(const TopoDS_Shape& solid, const TessellationOptions& options, BodyTessellation& out,
                         vn::progress::ProgressRange progress)
{
    if (solid.IsNull() || (!options.faces && !options.edges)) {
        return false;
    }

    vn::progress::ProgressScope stage(std::move(progress), {}, 1.0);
    if (stage.isCancelled()) {
        return false;
    }
    try {
        const std::lock_guard<std::mutex> mesh_lock(occtTessellationMutex());
        const detail::OrderedFacesAndEdges shapes = detail::mapFacesAndEdges(solid);
        const std::vector<TopoDS_Face>&     faces  = shapes.faces;
        const std::vector<TopoDS_Edge>&     edges  = shapes.edges;

        std::vector<ElementRecord> face_records(faces.size());
        std::vector<ElementRecord> edge_records(edges.size());
        std::vector<vn::models::Model::Entry> entries;

        const double face_share = options.edges ? 0.6 : 1.0;
        const double edge_share = options.faces ? 0.4 : 1.0;

        // Face path: query counts, plan bounded chunks, then fill chunk buffers with range tasks.
        bool face_mesh_ran = false;
        if (options.faces && !faces.empty()) {
            vn::progress::ProgressScope faces_stage(stage.next(face_share), {}, 1.0);
            vn::progress::ProgressScope mesher_stage(faces_stage.next(0.55), {}, 1.0);
            runMesher(solid, options, mesher_stage);
            if (mesher_stage.isCancelled()) {
                return false;
            }
            mesher_stage.complete();
            if (stage.isCancelled()) {
                return false;
            }
            face_mesh_ran = true;

            struct FaceSize {
                std::uint32_t nodes{ 0 };
                std::uint32_t triangles{ 0 };
            };
            std::vector<FaceSize>                 sizes(faces.size());
            std::vector<vn::geom::spatial::Aabbf> face_bounds(faces.size());
            {
                vn::progress::ProgressScope sizes_stage(faces_stage.next(0.10), {}, 1.0);
                const std::size_t sizes_task_count =
                  (faces.size() + kExtractionElementsPerTask - 1u) / kExtractionElementsPerTask;
                runExtractionTasks(
                    sizes_task_count,
                    [&](const std::size_t task_index) {
                        const std::size_t           begin = task_index * kExtractionElementsPerTask;
                        const std::size_t           end   = std::min(begin + kExtractionElementsPerTask, faces.size());
                        detail::FaceSanitizeScratch sanitize_scratch;
                        for (std::size_t face_index = begin; face_index < end; ++face_index) {
                            if (sizes_stage.isCancelled()) {
                                return;
                            }
                            std::uint32_t            node_count     = 0u;
                            std::uint32_t            triangle_count = 0u;
                            vn::geom::spatial::Aabbf bounds         = vn::geom::spatial::Aabbf::empty();
                            // Repair any uninitialized OCCT mesher slot BEFORE the bounds and chunk plan read the nodes:
                            // the repaired coordinates keep both the per-face span bounds and the chunked vertex data sane.
                            if (!detail::measureFaceForChunk(faces[face_index], options.deflection, sanitize_scratch, node_count, triangle_count, bounds)) {
                                continue;
                            }
                            sizes[face_index].nodes     = node_count;
                            sizes[face_index].triangles = triangle_count;
                            face_bounds[face_index]     = bounds;
                        }
                    },
                    &sizes_stage);
                if (sizes_stage.isCancelled() || faces_stage.isCancelled()) {
                    return false;
                }
                sizes_stage.complete();
            }

            std::vector<std::uint32_t> face_candidates;
            face_candidates.reserve(faces.size());
            for (std::size_t face_index = 0u; face_index < faces.size(); ++face_index) {
                if (sizes[face_index].triangles > 0u) {
                    face_candidates.push_back(static_cast<std::uint32_t>(face_index));
                }
            }
            const std::vector<std::uint32_t> face_order = spatialElementOrder(face_candidates, face_bounds);

            std::vector<FaceChunkBuild> chunks;
            std::vector<FacePlacement>  placements(faces.size());
            std::uint32_t               chunk_triangles = 0u;
            std::uint32_t               chunk_positions = 0u;
            std::uint32_t               chunk_first_triangle = 0u;
            bool                        chunk_open = false;

            const auto openChunk = [&]() {
                chunks.emplace_back();
                chunk_triangles      = 0u;
                chunk_positions      = 0u;
                chunk_first_triangle = 0u;
                chunk_open           = true;
            };
            const auto closeChunk = [&]() {
                if (!chunk_open) {
                    return;
                }
                FaceChunkBuild& chunk = chunks.back();
                chunk.positions.resize(chunk_positions);
                chunk.indices.resize(static_cast<std::size_t>(chunk_triangles) * 3u);
                if (options.compute_normals) {
                    chunk.normals.resize(chunk_positions);
                }
                chunk.spans.resize(chunk.face_indices.size());
                chunk_open = false;
            };

            for (const std::uint32_t face_index : face_order) {
                if (faces_stage.isCancelled()) {
                    return false;
                }
                const FaceSize& size = sizes[face_index];
                if (!chunk_open) {
                    openChunk();
                }
                else if (chunk_triangles + size.triangles > kFaceChunkTriangleBudget) {
                    closeChunk();
                    openChunk();
                }

                const std::uint32_t chunk_index = static_cast<std::uint32_t>(chunks.size() - 1u);
                FacePlacement       placement;
                placement.chunk_index    = chunk_index;
                placement.position_base  = chunk_positions;
                placement.index_base     = chunk_triangles * 3u;
                placement.normal_base    = chunk_positions;
                placement.first_triangle = chunk_first_triangle;
                placement.node_count     = size.nodes;
                placement.triangle_count = size.triangles;
                placements[face_index]   = placement;

                FaceChunkBuild& chunk = chunks.back();
                chunk.face_indices.push_back(face_index);
                chunk_triangles += size.triangles;
                chunk_positions += size.nodes;
                chunk_first_triangle += size.triangles;
            }
            closeChunk();

            if (!chunks.empty()) {
                struct FaceChunkTask {
                    std::size_t chunk_index{ 0 };
                    std::size_t begin{ 0 };
                    std::size_t end{ 0 };
                };
                std::vector<FaceChunkTask> chunk_tasks;
                for (std::size_t chunk_index = 0u; chunk_index < chunks.size(); ++chunk_index) {
                    const std::size_t slots_count = chunks[chunk_index].face_indices.size();
                    for (std::size_t begin = 0u; begin < slots_count; begin += kExtractionElementsPerTask) {
                        chunk_tasks.push_back(FaceChunkTask{
                          chunk_index,
                          begin,
                          std::min(begin + kExtractionElementsPerTask, slots_count),
                        });
                    }
                }
                vn::progress::ProgressScope extract_stage(faces_stage.next(0.35), {}, 1.0);
                std::atomic<bool>           fill_failed{ false };
                runExtractionTasks(chunk_tasks.size(), [&](const std::size_t task_index) {
                    const FaceChunkTask& task = chunk_tasks[task_index];
                    fillFaceChunkRange(faces,
                                       chunks[task.chunk_index],
                                       placements,
                                       face_bounds,
                                       options.compute_normals,
                                       task.begin,
                                       task.end,
                                       fill_failed,
                                       &extract_stage);
                }, &extract_stage);
                if (fill_failed.load(std::memory_order_acquire) || extract_stage.isCancelled() || faces_stage.isCancelled()) {
                    return false;
                }
                extract_stage.complete();

                for (std::size_t chunk_index = 0u; chunk_index < chunks.size(); ++chunk_index) {
                    if (faces_stage.isCancelled()) {
                        return false;
                    }
                    FaceChunkBuild& chunk = chunks[chunk_index];
                    if (chunk.indices.empty()) {
                        continue;
                    }
                    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
                    mesh->setPositions(std::move(chunk.positions));
                    mesh->setIndices(std::move(chunk.indices));
                    if (options.compute_normals) {
                        mesh->setNormals(std::move(chunk.normals));
                    }
                    vn::models::Model::Entry entry;
                    entry.mesh = std::move(mesh);
                    entries.push_back(std::move(entry));

                    const std::uint32_t entry_index = static_cast<std::uint32_t>(entries.size() - 1u);
                    for (std::size_t slot = 0u; slot < chunk.face_indices.size(); ++slot) {
                        const std::uint32_t face_index = chunk.face_indices[slot];
                        if (chunk.spans[slot].has_value()) {
                            ElementSpan span = *chunk.spans[slot];
                            span.entry       = entry_index;
                            face_records[face_index].span = span;
                        }
                    }
                }
            }
            faces_stage.complete();
        }

        // Edge path: copy face-mesh boundary polygons when faces were meshed, else discretize curves; then pack
        // bounded line-pair chunks.
        if (options.edges && !edges.empty()) {
            vn::progress::ProgressScope edges_stage(stage.next(edge_share), {}, 1.0);
            vn::progress::ProgressScope extract_stage(edges_stage.next(0.6), {}, 1.0);
            const EdgeExtraction extraction = extractEdgePolylines(edges, options, face_mesh_ran, &extract_stage);
            if (extract_stage.isCancelled() || stage.isCancelled()) {
                return false;
            }
            extract_stage.complete();
            const auto face_chunk_count = static_cast<std::uint32_t>(entries.size());

            struct EdgeChunk {
                vn::models::Vec3fArray  positions;
                vn::models::UInt32Array indices;
                std::vector<std::pair<std::uint32_t, ElementSpan>> spans; // edge ordinal + span
            };
            std::vector<EdgeChunk> chunks;
            std::uint32_t          chunk_segments = 0u;
            std::uint32_t          chunk_positions = 0u;
            bool                   chunk_open = false;

            const auto openEdgeChunk = [&]() {
                chunks.emplace_back();
                chunk_segments  = 0u;
                chunk_positions = 0u;
                chunk_open      = true;
            };
            const auto closeEdgeChunk = [&]() {
                if (!chunk_open) {
                    return;
                }
                const std::size_t chunk_index = chunks.size() - 1u;
                for (std::pair<std::uint32_t, ElementSpan>& pending : chunks.back().spans) {
                    pending.second.entry = face_chunk_count + static_cast<std::uint32_t>(chunk_index);
                }
                chunk_open = false;
            };

            std::vector<std::uint32_t>              edge_candidates;
            std::vector<vn::geom::spatial::Aabbf> edge_bounds(edges.size());
            edge_candidates.reserve(edges.size());
            for (std::size_t edge_index = 0u; edge_index < edges.size(); ++edge_index) {
                if (edges_stage.isCancelled()) {
                    return false;
                }
                const EdgeRange& range = extraction.ranges[edge_index];
                if (range.count < 2u) {
                    continue;
                }
                edge_bounds[edge_index] = range.bounds;
                edge_candidates.push_back(static_cast<std::uint32_t>(edge_index));
            }
            const std::vector<std::uint32_t> edge_order = spatialElementOrder(edge_candidates, edge_bounds);

            for (const std::uint32_t edge_index : edge_order) {
                if (edges_stage.isCancelled()) {
                    return false;
                }
                const EdgeRange& range = extraction.ranges[edge_index];
                const std::size_t task_index = edge_index / kExtractionElementsPerTask;
                const std::vector<vn::math::Vec3f>& pool = extraction.task_points[task_index];
                const std::span<const vn::math::Vec3f> points(pool.data() + range.first, range.count);
                const std::uint32_t segments = range.count - 1u;
                if (!chunk_open) {
                    openEdgeChunk();
                }
                else if (chunk_segments + segments > kEdgeChunkSegmentBudget) {
                    closeEdgeChunk();
                    openEdgeChunk();
                }

                EdgeChunk& chunk = chunks.back();
                const std::uint32_t first_segment = chunk_segments;
                const std::uint32_t base_position = chunk_positions;
                chunk.positions.insert(chunk.positions.end(), points.begin(), points.end());
                chunk.indices.reserve(chunk.indices.size() + static_cast<std::size_t>(segments) * 2u);
                for (std::uint32_t segment = 0u; segment < segments; ++segment) {
                    chunk.indices.push_back(base_position + segment);
                    chunk.indices.push_back(base_position + segment + 1u);
                }
                ElementSpan span;
                span.entry         = 0; // patched with the final entry index when the chunk closes
                span.first_ordinal = first_segment;
                span.count         = segments;
                span.bounds        = range.bounds;
                chunk.spans.emplace_back(edge_index, span);
                chunk_segments += segments;
                chunk_positions += range.count;
            }
            closeEdgeChunk();

            for (std::size_t chunk_index = 0u; chunk_index < chunks.size(); ++chunk_index) {
                if (edges_stage.isCancelled()) {
                    return false;
                }
                EdgeChunk& chunk = chunks[chunk_index];
                if (chunk.indices.empty()) {
                    continue;
                }
                auto mesh = vn::make_shared<vn::models::LineMesh>();
                mesh->setPositions(std::move(chunk.positions));
                mesh->setIndices(std::move(chunk.indices));
                if (options.compute_normals) {
                    mesh->setNormals(lineNormals(mesh->positions(), mesh->indices()));
                }
                const std::uint32_t entry_index = face_chunk_count + static_cast<std::uint32_t>(chunk_index);
                vn::models::Model::Entry entry;
                entry.mesh = std::move(mesh);
                entries.push_back(std::move(entry));

                for (const auto& [edge_ordinal, span] : chunk.spans) {
                    edge_records[edge_ordinal].span = span;
                }
            }
            edges_stage.complete();
        }

        if (stage.isCancelled()) {
            return false;
        }
        stage.complete();
        auto topology_map = vn::make_shared<TopologyMap>(std::move(face_records), std::move(edge_records));
        out.entries       = std::move(entries);
        out.topology_map  = std::move(topology_map);
        return true;
    }
    catch (const Standard_Failure&) {
        return false;
    }
    catch (const std::exception&) {
        return false;
    }
}

} // namespace

#endif // defined(VN_BREP_HAS_OCCT)

namespace detail {

std::vector<FaceTriangulation>
tessellateFaces(const vn::models::BrepShape& shape, const TessellationOptions& options,
                vn::progress::ProgressRange progress)
{
#if defined(VN_BREP_HAS_OCCT)
    const TopoDS_Shape* const solid = shape.shape();
    if (solid == nullptr || solid->IsNull()) {
        return {};
    }

    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        return {};
    }
    try {
        const std::lock_guard<std::mutex> mesh_lock(occtTessellationMutex());
        vn::progress::ProgressScope mesher_stage(scope.next(0.55), {}, 1.0);
        runMesher(*solid, options, mesher_stage);
        if (mesher_stage.isCancelled()) {
            return {};
        }
        mesher_stage.complete();
        vn::progress::ProgressScope extract_stage(scope.next(0.45), {}, 1.0);
        std::vector<FaceTriangulation> blocks =
          extractFaceBlocks(detail::mapFaces(*solid), options.compute_normals, options.deflection, &extract_stage);
        if (extract_stage.isCancelled()) {
            return {};
        }
        extract_stage.complete();
        return blocks;
    }
    catch (const Standard_Failure&) {
        return {}; // a backend failure is "no mesh", the same answer as no backend
    }
    catch (const std::exception&) {
        return {};
    }
#else
    (void)shape;
    (void)options;
    (void)progress;

    // Nothing is produced without the backend. hasBackend() tells a build-level cause from an input-level one.
    return {};
#endif
}

} // namespace detail

struct TessellationCache::Impl {
    std::size_t capacity{ TessellationCache::kDefaultCapacity };
    mutable std::mutex mutex; ///< Guards capacity and the OCCT entry/LRU tables for cross-thread projection use.

#if defined(VN_BREP_HAS_OCCT)
    struct Entry {
        vn::sptr<const Body>             body;
        TessellationOptions              options;
        vn::sptr<const BodyTessellation> data;
    };

    struct Key {
        vn::brep::PartId part{};
        vn::brep::BodyId body{};

        friend bool operator==(const Key&, const Key&) noexcept = default;
    };

    struct KeyHash {
        std::size_t operator()(const Key& key) const noexcept
        {
            return std::hash<std::uint64_t>{}(key.part.value()) ^
                   (std::hash<std::uint64_t>{}(key.body.value()) * 0x9e3779b97f4a7c15ULL);
        }
    };

    struct StoredEntry {
        Entry                        entry;
        std::list<Key>::iterator     order_it;
    };

    using Entries = std::unordered_map<Key, StoredEntry, KeyHash>;

    /// Keyed by (stable PartId, BodyId) so a new revision replaces the old entry without cross-part collisions.
    Entries        entries;
    std::list<Key> lru; ///< Front is most recently used; back is evicted first.

    /// Takes the least-recently-used entry when the capacity bound is exceeded, returning it to destroy after the
    /// cache lock is released; nullopt when no entry is due (or the order list is exhausted).
    std::optional<Entry> takeOverflow()
    {
        if (entries.size() <= capacity) {
            return std::nullopt;
        }
        while (!lru.empty()) {
            const Key victim = lru.back();
            lru.pop_back();
            const auto found = entries.find(victim);
            if (found == entries.end()) {
                continue; // defensive: ignore an order row whose entry is no longer in the table
            }
            Entry retired = std::move(found->second.entry);
            entries.erase(found);
            return retired;
        }
        return std::nullopt;
    }

    /// Drops least-recently-used entries until the capacity bound holds, returning the retired entries to destroy
    /// after the cache lock is released.
    void evictOverflow(std::vector<Entry>& retired)
    {
        while (entries.size() > capacity) {
            std::optional<Entry> victim = takeOverflow();
            if (!victim.has_value()) {
                break;
            }
            retired.push_back(std::move(*victim));
        }
    }
#endif
};

TessellationCache::TessellationCache()
  : TessellationCache(kDefaultCapacity)
{}

TessellationCache::TessellationCache(const std::size_t capacity)
  : impl_(std::make_unique<Impl>())
{
    impl_->capacity = capacity;
#if defined(VN_BREP_HAS_OCCT)
    std::vector<Impl::Entry> retired;
    impl_->evictOverflow(retired);
#endif
}

TessellationCache::~TessellationCache() = default;

TessellationCache::TessellationCache(TessellationCache&&) noexcept = default;

TessellationCache& TessellationCache::operator=(TessellationCache&&) noexcept = default;

void TessellationCache::clear() noexcept
{
#if defined(VN_BREP_HAS_OCCT)
    if (impl_ != nullptr) {
        // SWAP FIRST, DESTROY AFTER THE LOCK: clearing a large cache must not make another projection wait on record
        // vector destruction, and the swap itself is constant-time and non-throwing.
        Impl::Entries retired;
        {
            const std::lock_guard<std::mutex> lock(impl_->mutex);
            impl_->entries.swap(retired);
            impl_->lru.clear();
        }
    }
#endif
}

std::size_t TessellationCache::capacity() const noexcept
{
    if (impl_ == nullptr) {
        return 0u;
    }
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->capacity;
}

void TessellationCache::setCapacity(const std::size_t capacity)
{
    if (impl_ == nullptr) {
        return;
    }
#if defined(VN_BREP_HAS_OCCT)
    std::vector<Impl::Entry> retired;
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        const std::size_t excess = impl_->entries.size() > capacity ? impl_->entries.size() - capacity : 0U;
        // RESERVE BEFORE CHANGING THE BOUND: if the retirement vector cannot allocate, the cache keeps its old
        // capacity and entries instead of reporting a bound its entry count still exceeds.
        retired.reserve(excess);
        impl_->capacity = capacity;
        impl_->evictOverflow(retired);
    }
#else
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->capacity = capacity;
#endif
}

std::size_t TessellationCache::size() const noexcept
{
#if defined(VN_BREP_HAS_OCCT)
    if (impl_ == nullptr) {
        return 0u;
    }
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->entries.size();
#else
    return 0u;
#endif
}

#if defined(VN_BREP_HAS_OCCT)

namespace
{

/// Compares the two option sets that determine a body projection's output.
bool sameOptions(const TessellationOptions& left, const TessellationOptions& right)
{
    return left.deflection == right.deflection && left.angle == right.angle &&
           left.compute_normals == right.compute_normals && left.faces == right.faces && left.edges == right.edges;
}

/// One validated body projection ready to be stored in the cache.
struct RetainedBody {
    vn::brep::PartId     part{};
    vn::sptr<const Body> body;
    BodyTessellation     data;
};

/**
 * @brief Finds one source body revision by stable id inside a part's sorted body list.
 *
 * @param part Part definition to search.
 * @param id   Stable body id.
 * @return The body revision, or null when the part has no such body.
 */
vn::sptr<const Body> findSourceBody(const Part& part, const BodyId id)
{
    if (!id.isValid()) {
        return {};
    }
    const std::span<const vn::sptr<const Body>> bodies = part.bodies();
    const auto found = std::lower_bound(bodies.begin(), bodies.end(), id,
                                        [](const vn::sptr<const Body>& body, const BodyId wanted) {
                                            return body != nullptr && body->id() < wanted;
                                        });
    if (found == bodies.end() || *found == nullptr || (*found)->id() != id) {
        return {};
    }
    return *found;
}

/**
 * @brief Checks that every element span of @p records fits the body-local entries it names.
 *
 * @param records      Element records with already-rebased entry indices.
 * @param body_entries Body-local model entries those indices address.
 * @param faces        True to measure triangles, false to measure line segments.
 * @return true when every present span is non-empty and inside its entry's mesh range.
 */
bool elementSpansFit(const std::vector<ElementRecord>& records,
                     const std::span<const vn::models::Model::Entry> body_entries, const bool faces)
{
    for (const ElementRecord& record : records) {
        if (!record.span.has_value()) {
            continue;
        }
        const ElementSpan& span = *record.span;
        if (span.count == 0u || span.entry >= body_entries.size() || body_entries[span.entry].mesh == nullptr) {
            return false;
        }
        const vn::models::Mesh& mesh = *body_entries[span.entry].mesh;
        const std::size_t       available = faces ? mesh.triangleCount() : mesh.segmentCount();
        if (span.first_ordinal > available ||
            static_cast<std::size_t>(span.count) > available - span.first_ordinal) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Validates one topology body record and builds its body-local projection data for retention.
 *
 * @param assembly Source assembly the body belongs to.
 * @param record   Topology body record to validate.
 * @param entries  Projection model entries the record indices into.
 * @param options  Projection options the projection was built with.
 * @return The validated body revision and body-local data, or no value when the record is inconsistent.
 */
std::optional<RetainedBody> retainedBodyData(const Assembly& assembly, const AssemblyBodyRecord& record,
                                             const std::span<const vn::models::Model::Entry> entries,
                                             const TessellationOptions& options)
{
    if (record.topology_map == nullptr) {
        return std::nullopt;
    }
    const vn::rptr<const Part> part = assembly.part(record.part);
    if (part == nullptr) {
        return std::nullopt;
    }
    const vn::sptr<const Body> source_body = findSourceBody(*part, record.body);
    if (source_body == nullptr) {
        return std::nullopt;
    }
    const vn::brep::Topology& source_topology = source_body->topology();
    if (record.topology_map->faceCount() != source_topology.elementCount(ElementKind::Face) ||
        record.topology_map->edgeCount() != source_topology.elementCount(ElementKind::Edge)) {
        return std::nullopt;
    }

    BodyTessellation                                data;
    std::unordered_map<std::uint32_t, std::uint32_t> local_by_entry;
    local_by_entry.reserve(record.entries.size());
    data.entries.reserve(record.entries.size());
    for (const std::uint32_t absolute_entry : record.entries) {
        if (absolute_entry >= entries.size()) {
            return std::nullopt;
        }
        const vn::models::Model::Entry& entry = entries[absolute_entry];
        if (entry.mesh == nullptr) {
            return std::nullopt;
        }
        const bool entry_is_edge = entry.mesh->shapeType() == vn::models::ShapeType::LineMesh;
        if (entry_is_edge ? !options.edges : !options.faces) {
            return std::nullopt;
        }
        const std::size_t normal_count = entry.mesh->normals().size();
        if (options.compute_normals ? normal_count != entry.mesh->vertexCount() : normal_count != 0u) {
            return std::nullopt;
        }
        const std::uint32_t local_index = static_cast<std::uint32_t>(data.entries.size());
        if (!local_by_entry.emplace(absolute_entry, local_index).second) {
            return std::nullopt;
        }
        data.entries.push_back(entry);
    }

    const auto rebase = [&local_by_entry](std::vector<ElementRecord>& records) {
        for (ElementRecord& record : records) {
            if (!record.span.has_value()) {
                continue;
            }
            const auto found = local_by_entry.find(record.span->entry);
            if (found == local_by_entry.end()) {
                return false;
            }
            record.span->entry = found->second;
        }
        return true;
    };
    std::vector<ElementRecord> face_records = record.topology_map->faces();
    if (!rebase(face_records) || !elementSpansFit(face_records, data.entries, true)) {
        return std::nullopt;
    }
    std::vector<ElementRecord> edge_records = record.topology_map->edges();
    if (!rebase(edge_records) || !elementSpansFit(edge_records, data.entries, false)) {
        return std::nullopt;
    }
    data.topology_map = vn::make_shared<TopologyMap>(std::move(face_records), std::move(edge_records));
    return RetainedBody{ record.part, source_body, std::move(data) };
}

} // namespace

class TessellationCacheAccess {
  public:
    /**
     * @brief Returns the cached immutable body projection for @p body when its revision and options match.
     *
     * @details
     * - The cached projection is shared, not copied: only the handle moves under the cache lock, so a hit neither
     *   copies the body's element records under the mutex nor blocks another projection on their size. The caller
     *   shares the immutable map when the body sits at entry base zero, or copies and rebases its records after the
     *   lock is released when another body precedes it.
     *
     * @param cache   Cache to read.
     * @param body    Immutable body revision key.
     * @param options Projection options.
     * @param out     Receives the immutable cached body projection on a hit.
     * @return true on a cache hit.
     */
    static bool lookup(TessellationCache& cache,
                       const vn::brep::PartId part,
                       const Body&    body,
                       const TessellationOptions& options,
                       vn::sptr<const BodyTessellation>& out)
    {
        if (cache.impl_ == nullptr) {
            return false;
        }
        vn::sptr<const BodyTessellation> hit;
        {
            auto&                             impl = *cache.impl_;
            const std::lock_guard<std::mutex> lock(impl.mutex);
            const auto                        found = impl.entries.find(TessellationCache::Impl::Key{ part, body.id() });
            if (found == impl.entries.end() || found->second.entry.body.get() != &body ||
                !sameOptions(found->second.entry.options, options)) {
                return false;
            }
            impl.lru.splice(impl.lru.begin(), impl.lru, found->second.order_it);
            hit = found->second.entry.data;
        }
        // Replacing a caller's previous share may drop the last reference to a large projection; do that after the
        // cache mutex is released.
        out = std::move(hit);
        return true;
    }

    /**
     * @brief Stores the shared immutable projection @p data under @p body's immutable revision and @p options.
     *
     * @details
     * - Takes the already-shared projection handle so a fresh projection shares its one copy with the cache and a
     *   later hit only adds a reference; no record vector is copied under the cache lock.
     *
     * @param cache   Cache to write.
     * @param body    Immutable body revision key; keeps the address alive while cached.
     * @param options Projection options the data was produced with.
     * @param data    Immutable body projection to share; ignored when empty.
     */
    static void store(TessellationCache& cache,
                      const vn::brep::PartId part,
                      const vn::sptr<const Body>& body,
                      const TessellationOptions& options,
                      const vn::sptr<const BodyTessellation>& data)
    {
        if (cache.impl_ == nullptr || body == nullptr || data == nullptr) {
            return;
        }
        auto& impl = *cache.impl_;
        std::optional<TessellationCache::Impl::Entry> retired;
        {
            const std::lock_guard<std::mutex> lock(impl.mutex);
            if (impl.capacity == 0u) {
                return;
            }
            const TessellationCache::Impl::Key key{ part, body->id() };
            const auto                         found = impl.entries.find(key);
            if (found != impl.entries.end()) {
                // Same stable id: a new revision (or new options) replaces the superseded entry in place. Build the
                // replacement before moving the old entry out, then keep the old shared projection until the lock
                // is released.
                TessellationCache::Impl::Entry replacement{ body, options, data };
                retired.emplace(std::move(found->second.entry));
                found->second.entry = std::move(replacement);
                impl.lru.splice(impl.lru.begin(), impl.lru, found->second.order_it);
            }
            else {
                impl.lru.push_front(key);
                try {
                    const auto inserted = impl.entries.emplace(key, TessellationCache::Impl::StoredEntry{
                                                                       TessellationCache::Impl::Entry{ body, options, data },
                                                                       impl.lru.begin() });
                    if (!inserted.second) {
                        impl.lru.pop_front();
                        return;
                    }
                }
                catch (...) {
                    impl.lru.pop_front(); // the order row and the table row are one ownership
                    throw;
                }
                retired = impl.takeOverflow();
            }
        }
        // Retired entries and the topology maps they keep alive die here, after the cache mutex is released.
    }
};

#endif // defined(VN_BREP_HAS_OCCT)

void TessellationCache::retain(const Assembly& assembly, const TessellatedAssembly& display,
                               const TessellationOptions& options)
{
#if defined(VN_BREP_HAS_OCCT)
    if (impl_ == nullptr || display.model == nullptr || display.topology == nullptr ||
        (!options.faces && !options.edges)) {
        return;
    }
    const std::size_t cache_capacity = capacity();
    if (cache_capacity == 0u) {
        return;
    }
    const std::span<const vn::models::Model::Entry> entries = display.model->meshes();
    const std::span<const AssemblyBodyRecord>       bodies  = display.topology->bodies();

    // A sequential store of a longer valid sequence into the LRU leaves the last `capacity()` entries, so walking
    // from the end stops after the records that can survive and never copies bodies that would be evicted at once.
    std::vector<RetainedBody> pending;
    pending.reserve(std::min(bodies.size(), cache_capacity));
    for (std::size_t reverse = bodies.size(); reverse > 0u && pending.size() < cache_capacity; --reverse) {
        std::optional<RetainedBody> retained =
          retainedBodyData(assembly, bodies[reverse - 1u], entries, options);
        if (retained.has_value()) {
            pending.push_back(std::move(*retained));
        }
    }
    std::reverse(pending.begin(), pending.end());
    for (RetainedBody& item : pending) {
        const vn::sptr<const BodyTessellation> shared =
          vn::make_shared<BodyTessellation>(std::move(item.data));
        TessellationCacheAccess::store(*this, item.part, item.body, options, shared);
    }
#else
    (void)assembly;
    (void)display;
    (void)options;
#endif
}

AssemblyTopology::AssemblyTopology() = default;

AssemblyTopology::AssemblyTopology(std::vector<AssemblyBodyRecord> bodies, std::vector<AssemblyNodeRecord> nodes)
  : bodies_(std::move(bodies))
  , nodes_(std::move(nodes))
{
    node_by_path_.reserve(nodes_.size());
    for (std::uint32_t index = 0u; index < nodes_.size(); ++index) {
        node_by_path_.emplace(nodes_[index].path, index);
    }
}

std::span<const AssemblyBodyRecord> AssemblyTopology::bodies() const noexcept
{
    return bodies_;
}

std::span<const AssemblyNodeRecord> AssemblyTopology::nodeRecords() const noexcept
{
    return nodes_;
}

std::optional<std::uint32_t> AssemblyTopology::nodeIndex(const OccurrencePath& path) const noexcept
{
    const auto found = node_by_path_.find(path);
    return found != node_by_path_.end() ? std::optional<std::uint32_t>(found->second) : std::nullopt;
}

vn::rptr<const AssemblyBodyRecord> AssemblyTopology::body(PartId part, BodyId body) const noexcept
{
    if (!part.isValid() || !body.isValid()) {
        return nullptr;
    }
    // The sidecar contract stores body records in ascending (part, body) order, so lookup is logarithmic rather than
    // a scan over every body definition of a large assembly.
    const auto found = std::lower_bound(bodies_.begin(), bodies_.end(), std::pair{ part, body },
                                        [](const AssemblyBodyRecord& record, const std::pair<PartId, BodyId>& key) {
                                            return record.part < key.first ||
                                                   (record.part == key.first && record.body < key.second);
                                        });
    return found != bodies_.end() && found->part == part && found->body == body ? &*found : nullptr;
}

vn::rptr<const AssemblyBodyRecord> AssemblyTopology::bodyForNodeEntry(std::uint32_t node, std::uint32_t entry) const noexcept
{
    if (node >= nodes_.size() || !nodes_[node].part.isValid()) {
        return nullptr;
    }
    const PartId part  = nodes_[node].part;
    const auto   first = std::lower_bound(bodies_.begin(), bodies_.end(), part,
                                          [](const AssemblyBodyRecord& record, const PartId wanted) {
                                              return record.part < wanted;
                                          });
    for (auto body = first; body != bodies_.end() && body->part == part; ++body) {
        if (std::find(body->entries.begin(), body->entries.end(), entry) != body->entries.end()) {
            return &*body;
        }
    }
    return nullptr;
}

bool AssemblyTopology::matchesModel(const vn::models::Model& model) const
{
    if (nodes_.size() != model.nodes().size() || nodes_.empty() || model.root() >= model.nodes().size() ||
        node_by_path_.size() != nodes_.size()) {
        return false;
    }
    if (!nodes_[model.root()].path.empty() || nodes_[model.root()].part.isValid()) {
        return false;
    }

    // Node records must form the same path tree as the model node tree: each child path extends its parent path by
    // exactly one valid occurrence id, and every model node is reachable from the root once.
    std::vector<bool>                        reached(nodes_.size(), false);
    std::vector<std::uint32_t>               stack{ model.root() };
    reached[model.root()] = true;
    while (!stack.empty()) {
        const std::uint32_t parent = stack.back();
        stack.pop_back();
        const std::span<const OccurrenceId> parent_ids = nodes_[parent].path.ids();
        for (const std::uint32_t child : model.nodes()[parent].children) {
            if (child >= nodes_.size() || reached[child]) {
                return false;
            }
            const std::span<const OccurrenceId> child_ids = nodes_[child].path.ids();
            if (child_ids.size() != parent_ids.size() + 1u || !child_ids.back().isValid()) {
                return false;
            }
            for (std::size_t index = 0u; index < parent_ids.size(); ++index) {
                if (child_ids[index] != parent_ids[index]) {
                    return false;
                }
            }
            reached[child] = true;
            stack.push_back(child);
        }
    }
    if (std::find(reached.begin(), reached.end(), false) != reached.end()) {
        return false;
    }

    const std::span<const vn::models::Model::Entry> entries = model.meshes();
    std::vector<bool>                               owned_entry(entries.size(), false);
    // Membership stamps let each body's face/edge records check their absolute ElementSpan::entry in O(1);
    // 0 means "not in the current body", and each body gets a fresh non-zero stamp.
    std::vector<std::uint32_t> entry_member(entries.size(), 0u);
    std::uint32_t              body_marker = 0u;
    // Body records are stored by ascending part/body id. Precompute each part's flattened entry list once so the
    // per-node check below is a lookup instead of an O(nodes x bodies) scan with a temporary allocation per node.
    std::vector<std::pair<PartId, std::vector<std::uint32_t>>> entries_by_part;
    entries_by_part.reserve(bodies_.size());
    bool   seen_body = false;
    PartId previous_part;
    BodyId previous_body;
    for (const AssemblyBodyRecord& body : bodies_) {
        if (seen_body && (body.part < previous_part || (body.part == previous_part && body.body <= previous_body))) {
            return false;
        }
        seen_body     = true;
        previous_part = body.part;
        previous_body = body.body;
        if (!body.part.isValid() || !body.body.isValid() || body.topology_map == nullptr ||
            !body.topology_map->matchesModel(model)) {
            return false;
        }
        ++body_marker;
        for (const std::uint32_t entry : body.entries) {
            if (entry >= entries.size() || entries[entry].mesh == nullptr || owned_entry[entry]) {
                return false;
            }
            owned_entry[entry]  = true;
            entry_member[entry] = body_marker;
        }
        const auto belongs_to_body = [&entry_member, body_marker](const std::uint32_t entry) {
            return entry < entry_member.size() && entry_member[entry] == body_marker;
        };
        for (const ElementRecord& record : body.topology_map->faces()) {
            if (record.span.has_value() && !belongs_to_body(record.span->entry)) {
                return false;
            }
        }
        for (const ElementRecord& record : body.topology_map->edges()) {
            if (record.span.has_value() && !belongs_to_body(record.span->entry)) {
                return false;
            }
        }
        if (entries_by_part.empty() || entries_by_part.back().first != body.part) {
            entries_by_part.emplace_back(body.part, std::vector<std::uint32_t>{});
        }
        entries_by_part.back().second.insert(entries_by_part.back().second.end(), body.entries.begin(),
                                             body.entries.end());
    }
    if (std::find(owned_entry.begin(), owned_entry.end(), false) != owned_entry.end()) {
        return false;
    }

    // Every model node must carry exactly the entries its part's body records own, and no entries for assembly/root
    // nodes. Body records are stored by ascending part/body id, so the concatenation is deterministic.
    for (std::size_t node_index = 0u; node_index < nodes_.size(); ++node_index) {
        const AssemblyNodeRecord&      node       = nodes_[node_index];
        const vn::models::Model::Node& model_node = model.nodes()[node_index];
        if (!node.part.isValid()) {
            if (!model_node.meshes.empty()) {
                return false;
            }
            continue;
        }
        const auto found = std::lower_bound(entries_by_part.begin(), entries_by_part.end(), node.part,
                                            [](const auto& entry, const PartId wanted) { return entry.first < wanted; });
        if (found == entries_by_part.end() || found->first != node.part || found->second.empty() ||
            model_node.meshes != found->second) {
            return false;
        }
    }
    return true;
}

bool AssemblyTopology::matchesAssembly(const Assembly& assembly) const
{
    if (!validateAssembly(assembly).empty() || node_by_path_.size() != nodes_.size()) {
        return false;
    }

    // Body records must cover every source body exactly once, in ascending part/body id order, with the same face
    // and edge table sizes as the source topology.
    std::vector<std::pair<PartId, BodyId>> expected_bodies;
    for (const vn::sptr<const Part>& part : assembly.parts()) {
        for (const vn::sptr<const Body>& body : part->bodies()) {
            expected_bodies.emplace_back(part->id(), body->id());
        }
    }
    if (bodies_.size() != expected_bodies.size()) {
        return false;
    }
    for (std::size_t index = 0u; index < expected_bodies.size(); ++index) {
        const AssemblyBodyRecord& record = bodies_[index];
        const auto& [part_id, body_id]   = expected_bodies[index];
        if (record.part != part_id || record.body != body_id || record.topology_map == nullptr) {
            return false;
        }
        const Part* part = assembly.part(part_id);
        const Body* body = part != nullptr ? part->body(body_id) : nullptr;
        if (body == nullptr ||
            record.topology_map->faceCount() != body->topology().elementCount(ElementKind::Face) ||
            record.topology_map->edgeCount() != body->topology().elementCount(ElementKind::Edge)) {
            return false;
        }
    }

    // Node records must cover the expanded expansion paths exactly once with the source's part targets.
    std::unordered_map<OccurrencePath, PartId, OccurrencePathHash> expected_nodes;
    expected_nodes.emplace(OccurrencePath{}, PartId{});
    const auto expand = [&](auto&& self, AssemblyId definition_id, const OccurrencePath& path) -> bool {
        const AssemblyDefinition* definition = assembly.definition(definition_id);
        if (definition == nullptr) {
            return false;
        }
        for (const Occurrence& occurrence : definition->occurrences()) {
            const OccurrencePath child_path = path.appended(occurrence.id);
            PartId               target_part;
            if (occurrence.placesPart()) {
                target_part = *occurrence.part();
            }
            if (!expected_nodes.emplace(child_path, target_part).second) {
                return false;
            }
            if (occurrence.placesAssembly() && !self(self, *occurrence.assembly(), child_path)) {
                return false;
            }
        }
        return true;
    };
    if (!expand(expand, assembly.root(), OccurrencePath{}) || expected_nodes.size() != nodes_.size()) {
        return false;
    }
    for (const AssemblyNodeRecord& node : nodes_) {
        const auto found = expected_nodes.find(node.path);
        if (found == expected_nodes.end() || found->second != node.part) {
            return false;
        }
    }
    return true;
}

bool TessellatedAssembly::matches(const Assembly& assembly) const
{
    if (model == nullptr || topology == nullptr || !topology->matchesModel(*model) ||
        !topology->matchesAssembly(assembly)) {
        return false;
    }
    const AssemblyDefinition* root_definition = assembly.definition(assembly.root());
    if (root_definition == nullptr) {
        return false;
    }
    const std::span<const AssemblyNodeRecord> node_records = topology->nodeRecords();
    for (std::size_t index = 0u; index < node_records.size(); ++index) {
        const AssemblyNodeRecord&      record = node_records[index];
        const vn::models::Model::Node& node   = model->nodes()[index];
        if (record.path.empty()) {
            if (record.part.isValid() || node.name != root_definition->name() ||
                node.transform != vn::math::Mat4d{}) {
                return false;
            }
            continue;
        }

        const AssemblyDefinition* definition = root_definition;
        const std::span<const OccurrenceId> ids = record.path.ids();
        for (std::size_t edge = 0u; edge + 1u < ids.size(); ++edge) {
            const Occurrence* occurrence = definition->occurrence(ids[edge]);
            if (occurrence == nullptr || !occurrence->placesAssembly()) {
                return false;
            }
            definition = assembly.definition(*occurrence->assembly());
            if (definition == nullptr) {
                return false;
            }
        }
        const Occurrence* occurrence = definition->occurrence(ids.back());
        if (occurrence == nullptr || node.name != occurrence->name || node.transform != occurrence->transform) {
            return false;
        }
        if (occurrence->placesPart()) {
            if (record.part != *occurrence->part()) {
                return false;
            }
        }
        else if (record.part.isValid()) {
            return false;
        }
    }
    return true;
}

vn::sptr<TessellatedAssembly> tessellateToAssembly(const Assembly& assembly, const TessellationOptions& options)
{
    return tessellateToAssembly(assembly, options, nullptr, {});
}

vn::sptr<TessellatedAssembly> tessellateToAssembly(const Assembly& assembly, const TessellationOptions& options,
                                                   TessellationCache* cache)
{
    return tessellateToAssembly(assembly, options, cache, {});
}

vn::sptr<TessellatedAssembly> tessellateToAssembly(const Assembly& assembly, const TessellationOptions& options,
                                                   TessellationCache* cache,
                                                   vn::progress::ProgressRange progress)
{
#if defined(VN_BREP_HAS_OCCT)
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        return {};
    }
    if ((!options.faces && !options.edges) || !validateAssembly(assembly).empty()) {
        return {};
    }
    const std::span<const vn::sptr<const AssemblyDefinition>> definitions = assembly.definitions();
    const std::span<const vn::sptr<const Part>>               parts       = assembly.parts();
    const vn::rptr<const AssemblyDefinition>                   root_definition = assembly.definition(assembly.root());

    std::size_t total_bodies = 0u;
    for (const vn::sptr<const Part>& part : parts) {
        total_bodies += part->bodies().size();
    }
    const double body_step = total_bodies > 0u ? 1.0 / static_cast<double>(total_bodies) : 1.0;

    try {
        std::vector<vn::models::Model::Entry> entries;
        std::vector<AssemblyBodyRecord>       body_records;
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> part_entries_by_id;

        for (const vn::sptr<const Part>& part_pointer : parts) {
            const Part&                    part = *part_pointer;
            std::vector<std::uint32_t>     part_entries;
            for (const vn::sptr<const Body>& body_pointer : part.bodies()) {
                if (scope.isCancelled()) {
                    return {};
                }
                vn::progress::ProgressRange body_progress = scope.next(body_step);
                const Body& body = *body_pointer;
                const vn::rptr<const vn::models::BrepShape> shape = body.shape();
                if (shape == nullptr || !shape->isValid() || shape->shape() == nullptr || shape->shape()->IsNull()) {
                    return {};
                }

                vn::sptr<const BodyTessellation> body_tessellation;
                bool                             cached = false;
                if (cache != nullptr) {
                    cached = TessellationCacheAccess::lookup(*cache, part.id(), body, options, body_tessellation);
                }
                if (cached) {
                    body_progress.complete();
                }
                if (!cached) {
                    auto fresh = vn::make_shared<BodyTessellation>();
                    if (!tessellateShapeBody(*shape->shape(), options, *fresh, std::move(body_progress))) {
                        return {};
                    }
                    if (scope.isCancelled()) {
                        return {};
                    }
                    if (fresh->topology_map == nullptr ||
                        fresh->topology_map->faceCount() != body.topology().elementCount(ElementKind::Face) ||
                        fresh->topology_map->edgeCount() != body.topology().elementCount(ElementKind::Edge)) {
                        return {}; // the source topology table does not describe this shape revision
                    }
                    if (cache != nullptr) {
                        TessellationCacheAccess::store(*cache, part.id(), body_pointer, options, fresh);
                    }
                    body_tessellation = fresh;
                }
                if (body_tessellation == nullptr) {
                    return {};
                }

                const BodyTessellation& projection = *body_tessellation;
                const std::uint32_t     base_entry = static_cast<std::uint32_t>(entries.size());
                const std::uint32_t     body_entry_count = static_cast<std::uint32_t>(projection.entries.size());
                entries.insert(entries.end(), projection.entries.begin(), projection.entries.end());
                // A BODY AT ENTRY BASE ZERO SHARES ITS IMMUTABLE LOCAL MAP: its span indices already name this
                // model's entries 0..n-1, so the hot single-body projection copies no element records at all. A body
                // placed after another one copies and rebases both tables for its own base.
                vn::sptr<const TopologyMap> topology_map = projection.topology_map;
                if (base_entry != 0U) {
                    std::vector<ElementRecord> face_records = rebaseBodyRecords(projection.topology_map->faces(), base_entry);
                    std::vector<ElementRecord> edge_records = rebaseBodyRecords(projection.topology_map->edges(), base_entry);
                    topology_map = vn::make_shared<TopologyMap>(std::move(face_records), std::move(edge_records));
                }

                AssemblyBodyRecord body_record;
                body_record.part         = part.id();
                body_record.body         = body.id();
                body_record.topology_map = std::move(topology_map);
                body_record.entries.reserve(body_entry_count);
                for (std::uint32_t offset = 0u; offset < body_entry_count; ++offset) {
                    const std::uint32_t entry_index = base_entry + offset;
                    body_record.entries.push_back(entry_index);
                    part_entries.push_back(entry_index);
                }
                body_records.push_back(std::move(body_record));
            }
            if (scope.isCancelled()) {
                return {};
            }
            part_entries_by_id.emplace(part.id().value(), std::move(part_entries));
        }

        if (entries.empty() || scope.isCancelled()) {
            return {};
        }

        std::vector<vn::models::Model::Node> model_nodes;
        std::vector<AssemblyNodeRecord>      node_records;
        model_nodes.push_back(vn::models::Model::Node{});
        model_nodes.front().name = root_definition->name();
        node_records.push_back(AssemblyNodeRecord{ OccurrencePath{}, PartId{} });

        const auto expand = [&](auto&& self, AssemblyId definition_id, const OccurrencePath& parent_path,
                                std::uint32_t parent_model_node) -> bool {
            const vn::rptr<const AssemblyDefinition> definition = assembly.definition(definition_id);
            if (definition == nullptr) {
                return false;
            }
            for (const Occurrence& occurrence : definition->occurrences()) {
                const OccurrencePath child_path = parent_path.appended(occurrence.id);
                const std::uint32_t child_model_node = static_cast<std::uint32_t>(model_nodes.size());
                model_nodes.push_back(vn::models::Model::Node{});
                model_nodes[child_model_node].name      = occurrence.name;
                model_nodes[child_model_node].transform = occurrence.transform;
                model_nodes[parent_model_node].children.push_back(child_model_node);

                AssemblyNodeRecord node_record;
                node_record.path = child_path;
                if (occurrence.placesPart()) {
                    const PartId part_id = *occurrence.part();
                    node_record.part      = part_id;
                    const auto found      = part_entries_by_id.find(part_id.value());
                    if (found == part_entries_by_id.end()) {
                        return false;
                    }
                    model_nodes[child_model_node].meshes = found->second;
                }
                node_records.push_back(std::move(node_record));

                if (occurrence.placesAssembly()) {
                    if (!self(self, *occurrence.assembly(), child_path, child_model_node)) {
                        return false;
                    }
                }
            }
            return true;
        };
        if (!expand(expand, assembly.root(), OccurrencePath{}, 0u) || scope.isCancelled()) {
            return {};
        }
        scope.complete();

        auto model = vn::make_shared<vn::models::Model>();
        model->setRoot(0u);
        model->setNodes(std::move(model_nodes));
        model->setMeshes(std::move(entries));

        auto topology = vn::make_shared<AssemblyTopology>(std::move(body_records), std::move(node_records));
        auto result   = vn::make_shared<TessellatedAssembly>();
        result->model = std::move(model);
        result->topology = std::move(topology);
        return result;
    }
    catch (const std::exception&) {
        return {};
    }
#else
    (void)assembly;
    (void)options;
    (void)cache;
    (void)progress;
    return {};
#endif
}

vn::sptr<vn::models::TriangleMesh>
tessellateToMesh(const vn::models::BrepShape& shape, const TessellationOptions& options)
{
    return tessellateToMesh(shape, options, {});
}

vn::sptr<vn::models::TriangleMesh>
tessellateToMesh(const vn::models::BrepShape& shape, const TessellationOptions& options,
                 vn::progress::ProgressRange progress)
{
    try {
        if (!options.faces) {
            return {};
        }
        const std::vector<detail::FaceTriangulation> faces =
          detail::tessellateFaces(shape, options, std::move(progress));

        std::size_t position_count = 0u;
        std::size_t index_count    = 0u;
        std::size_t normal_count   = 0u;
        for (const detail::FaceTriangulation& face : faces) {
            position_count += face.positions.size();
            index_count += face.indices.size();
            normal_count += face.normals.size();
        }
        if (index_count == 0u) {
            return {};
        }

        // The one merged mesh keeps the per-face blocks back to back: each block's positions land at a fixed
        // base and its zero-based indices are shifted by that base, which is what makes the merged mesh identical
        // to one triangulated in this space in the first place.
        vn::models::Vec3fArray  positions;
        vn::models::UInt32Array indices;
        vn::models::Vec3fArray  normals;
        positions.reserve(position_count);
        indices.reserve(index_count);
        normals.reserve(normal_count);

        for (const detail::FaceTriangulation& face : faces) {
            const auto base = static_cast<std::uint32_t>(positions.size());
            positions.insert(positions.end(), face.positions.begin(), face.positions.end());
            for (const std::uint32_t index : face.indices) {
                indices.push_back(base + index);
            }
            normals.insert(normals.end(), face.normals.begin(), face.normals.end());
        }

        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions(std::move(positions));
        mesh->setIndices(std::move(indices));
        if (options.compute_normals) {
            mesh->setNormals(std::move(normals));
        }
        return mesh;
    }
    catch (const std::exception&) {
        return {};
    }
}

VN_BREP_NS_END
