#include <vine/brep/Tessellation.hpp>

#include <atomic>
#include <cstdint>
#include <exception>
#include <future>
#include <optional>
#include <utility>
#include <vector>

#if defined(VN_BREP_HAS_OCCT)
#    include <BRepMesh_IncrementalMesh.hxx>
#    include <BRep_Tool.hxx>
#    include <GeomLib.hxx>
#    include <Geom_Surface.hxx>
#    include <IMeshTools_Parameters.hxx>
#    include <NCollection_IndexedMap.hxx>
#    include <Poly_Connect.hxx>
#    include <Poly_Triangulation.hxx>
#    include <Poly_Triangle.hxx>
#    include <Precision.hxx>
#    include <Standard_Failure.hxx>
#    include <TopAbs_Orientation.hxx>
#    include <TopExp.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopTools_ShapeMapHasher.hxx>
#    include <TopoDS.hxx>
#    include <TopoDS_Face.hxx>
#    include <TopoDS_Shape.hxx>
#    include <gp_Dir.hxx>
#    include <gp_Pnt.hxx>
#    include <gp_Trsf.hxx>
#    include <gp_XYZ.hxx>
#endif

#include <vine/ThreadPool.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "FaceTessellation.hpp"

VN_BREP_NS_BEGIN

#if defined(VN_BREP_HAS_OCCT)

namespace {

/**
 * @brief Appends one normal per node of @p triangulation, in the solid's own space.
 *
 * @details
 * - Normals stored in the triangulation are used as they are; otherwise the surface normal at the node's UV
 *   coordinate is estimated, and a face without UV nodes falls back to the area-weighted average of its incident
 *   triangles.
 * - A reversed face flips the block it appended, because its triangulation carries the surface's own orientation.
 *
 * @param face          The face the triangulation belongs to.
 * @param triangulation The face's triangulation, one node per entry of the block.
 * @param location      Placement of the triangulation inside the solid.
 * @param normals       Output array; the face's block is appended at its end.
 */
void appendFaceNormals(const TopoDS_Face&                     face,
                       const Handle(Poly_Triangulation) &      triangulation,
                       const TopLoc_Location&                 location,
                       vn::models::Vec3fArray&               normals)
{
    const std::size_t block_begin = normals.size();
    const int         node_count  = triangulation->NbNodes();

    const auto append_direction = [&](const gp_Dir& direction) {
        gp_Dir placed = direction;
        placed.Transform(location.Transformation());
        normals.emplace_back(static_cast<float>(placed.X()), static_cast<float>(placed.Y()), static_cast<float>(placed.Z()));
    };

    if (triangulation->HasNormals()) {
        for (int node = 1; node <= node_count; ++node) {
            append_direction(triangulation->Normal(node));
        }
    }
    else {
        Poly_Connect connect(triangulation);

        // The face's location is cleared first: BRep_Tool::Surface wants the surface the face lies on, and the
        // placement is applied to the normal through @p location afterwards.
        const Handle(Geom_Surface) surface = BRep_Tool::Surface(TopoDS::Face(face.Located(TopLoc_Location{})));

        for (int node = 1; node <= node_count; ++node) {
            gp_Dir estimated;

            if (!surface.IsNull() && triangulation->HasUVNodes() &&
                GeomLib::NormEstim(surface, triangulation->UVNode(node), Precision::Confusion(), estimated)) {
                append_direction(estimated);
                continue;
            }

            // No surface estimate: average the unit normals of the triangles around this node, so a large triangle
            // does not outweigh a small one.
            gp_XYZ accumulated(0.0, 0.0, 0.0);
            for (connect.Initialize(node); connect.More(); connect.Next()) {
                Standard_Integer first  = 0;
                Standard_Integer second = 0;
                Standard_Integer third  = 0;
                triangulation->Triangle(connect.Value()).Get(first, second, third);

                const gp_XYZ edge_a = triangulation->Node(second).Coord() - triangulation->Node(first).Coord();
                const gp_XYZ edge_b = triangulation->Node(third).Coord() - triangulation->Node(second).Coord();
                const gp_XYZ cross  = edge_a ^ edge_b;

                const double length = cross.Modulus();
                if (length > Precision::Confusion()) {
                    accumulated += cross / length;
                }
            }

            if (accumulated.Modulus() > Precision::Confusion()) {
                estimated.SetCoord(accumulated.X(), accumulated.Y(), accumulated.Z());
                append_direction(estimated);
            }
            else {
                // A degenerate corner still needs a unit normal: +Z is as good as any and keeps the array in step
                // with the positions.
                append_direction(gp_Dir(0.0, 0.0, 1.0));
            }
        }
    }

    if (face.Orientation() == TopAbs_REVERSED) {
        for (std::size_t index = block_begin; index < normals.size(); ++index) {
            normals[index] = -normals[index];
        }
    }
}

/**
 * @brief Copies one meshed face's triangulation into a block, in the solid's own space.
 *
 * @details
 * - A read-only walk over the meshed shape: the triangulation is already attached to the face, so several faces
 *   are extracted concurrently; the returned block is the only state this call creates.
 *
 * @param face            Face whose triangulation the mesher produced.
 * @param compute_normals Whether one normal per vertex is produced.
 * @return The face's positions, zero-based indices and, when requested, normals; empty when the face holds no triangle.
 */
[[nodiscard]] std::optional<detail::FaceTriangulation> extractFace(const TopoDS_Face& face, bool compute_normals)
{
    TopLoc_Location location;

    const Handle(Poly_Triangulation) triangulation = BRep_Tool::Triangulation(face, location);
    if (triangulation.IsNull()) {
        return std::nullopt; // a face the mesher could not triangulate contributes nothing
    }
    if (triangulation->NbTriangles() == 0) {
        return std::nullopt; // no triangle means no drawable face: an empty block would make an invalid mesh
    }

    detail::FaceTriangulation block;
    block.positions.reserve(static_cast<std::size_t>(triangulation->NbNodes()));
    block.indices.reserve(static_cast<std::size_t>(triangulation->NbTriangles()) * 3u);

    for (int node = 1; node <= triangulation->NbNodes(); ++node) {
        gp_Pnt vertex = triangulation->Node(node);
        vertex.Transform(location.Transformation());
        block.positions.emplace_back(static_cast<float>(vertex.X()), static_cast<float>(vertex.Y()), static_cast<float>(vertex.Z()));
    }

    for (int triangle_index = 1; triangle_index <= triangulation->NbTriangles(); ++triangle_index) {
        Standard_Integer first  = 0;
        Standard_Integer second = 0;
        Standard_Integer third  = 0;
        triangulation->Triangle(triangle_index).Get(first, second, third);

        if (face.Orientation() == TopAbs_REVERSED) {
            std::swap(first, second); // the winding follows the face, not the surface
        }

        block.indices.push_back(static_cast<std::uint32_t>(first - 1));
        block.indices.push_back(static_cast<std::uint32_t>(second - 1));
        block.indices.push_back(static_cast<std::uint32_t>(third - 1));
    }

    if (compute_normals) {
        appendFaceNormals(face, triangulation, location, block.normals);
    }

    return block;
}

/**
 * @brief Extracts every face's block, one task per face on the process-wide pool.
 *
 * @details
 * - OCCT meshes the faces in parallel (`IMeshTools_Parameters::InParallel`), but the extraction that follows is ours.
 *   After `Perform()` the triangulations are attached to the read-only shape, so each face is an independent task.
 * - The first task that throws marks the run failed: tasks that have not started return without doing any work,
 *   while the ones already running finish. That exception is rethrown once every enqueued task has joined.
 * - Results land in per-face slots and are compacted in face order, so the blocks and their order match a serial walk.
 *
 * @param faces           Faces of the meshed shape, in face order.
 * @param compute_normals Whether one normal per vertex is produced.
 * @return One block per face that produced triangles, in the order of @p faces.
 */
std::vector<detail::FaceTriangulation> extractFaceBlocks(const std::vector<TopoDS_Face>& faces, bool compute_normals)
{
    std::vector<std::optional<detail::FaceTriangulation>> slots(faces.size());
    std::atomic<bool>                                     failed{ false };

    vn::ThreadPool&                pool = vn::ThreadPool::defaultPool();
    std::vector<std::future<void>> tasks;
    tasks.reserve(faces.size());

    std::exception_ptr failure;
    try {
        for (std::size_t face_index = 0u; face_index < faces.size(); ++face_index) {
            tasks.push_back(pool.enqueue([&faces, &slots, &failed, compute_normals, face_index]() {
                if (failed.load(std::memory_order_acquire)) {
                    return; // an earlier face failed: do not start another one
                }
                try {
                    slots[face_index] = extractFace(faces[face_index], compute_normals);
                }
                catch (...) {
                    failed.store(true, std::memory_order_release);
                    throw; // the packaged task keeps the original exception for the join below
                }
            }));
        }
    }
    catch (...) {
        // A refusal (a stopped pool) leaves the already-queued tasks running: they are drained below.
        failed.store(true, std::memory_order_release);
        failure = std::current_exception();
    }

    // Join EVERY enqueued task before leaving this frame: the callables hold references to the locals above, so the
    // first `get()` that throws must not skip the others still writing into them.
    for (std::future<void>& task : tasks) {
        try {
            task.get();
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

    std::vector<detail::FaceTriangulation> blocks;
    blocks.reserve(faces.size());
    for (std::optional<detail::FaceTriangulation>& slot : slots) {
        if (slot.has_value()) {
            blocks.push_back(std::move(*slot));
        }
    }
    return blocks;
}

} // namespace

#endif // defined(VN_BREP_HAS_OCCT)

namespace detail {

std::vector<FaceTriangulation>
tessellateFaces(const vn::models::BrepShape& shape, const TessellationOptions& options)
{
#if defined(VN_BREP_HAS_OCCT)
    const TopoDS_Shape* const solid = shape.shape();
    if (solid == nullptr || solid->IsNull()) {
        return {};
    }

    try {
        IMeshTools_Parameters parameters;
        parameters.Deflection           = options.deflection;
        parameters.Angle                = options.angle;
        parameters.InParallel           = true;
        parameters.Relative             = false; // the option is an absolute length, not a fraction of the face
        parameters.InternalVerticesMode = false;
        parameters.CleanModel           = true;

        BRepMesh_IncrementalMesh mesher(*solid, parameters);
        mesher.Perform();

        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
        TopExp::MapShapes(*solid, TopAbs_FACE, faces);

        std::vector<TopoDS_Face> face_list;
        face_list.reserve(static_cast<std::size_t>(faces.Extent()));
        for (int face_index = 1; face_index <= faces.Extent(); ++face_index) {
            face_list.push_back(TopoDS::Face(faces.FindKey(face_index)));
        }
        return extractFaceBlocks(face_list, options.compute_normals);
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

    // Nothing is produced without the backend. hasBackend() tells a build-level cause from an input-level one.
    return {};
#endif
}

} // namespace detail

vn::sptr<vn::models::Model>
tessellateToModel(const vn::models::BrepShape& shape, const TessellationOptions& options)
{
    try {
        // Edges: `models` has no curve geometry yet, so `options.edges` contributes nothing today
        // (`.ai/backlog/brep.md`); only the face pass can produce geometry.
        std::vector<detail::FaceTriangulation> faces =
            options.faces ? detail::tessellateFaces(shape, options) : std::vector<detail::FaceTriangulation>{};
        if (faces.empty()) {
            return {};
        }

        std::vector<vn::models::Model::Node> nodes;
        nodes.reserve(faces.size() + 1u);
        nodes.emplace_back(); // node 0 is the solid itself: named after it and drawing nothing directly
        nodes.front().name = shape.name();
        nodes.front().children.reserve(faces.size());

        std::vector<vn::models::Model::Entry> entries;
        entries.reserve(faces.size());

        for (detail::FaceTriangulation& face : faces) {
            auto mesh = vn::make_shared<vn::models::TriangleMesh>();
            mesh->setPositions(std::move(face.positions));
            mesh->setIndices(std::move(face.indices));
            if (options.compute_normals) {
                mesh->setNormals(std::move(face.normals));
            }

            const auto entry_index = static_cast<std::uint32_t>(entries.size());
            vn::models::Model::Entry entry;
            entry.mesh = std::move(mesh);
            entries.push_back(std::move(entry));

            // One node per face: a face is addressed by its own node, not by an entry the solid's root carries.
            vn::models::Model::Node face_node;
            face_node.meshes.push_back(entry_index);
            nodes.front().children.push_back(static_cast<std::uint32_t>(nodes.size()));
            nodes.push_back(std::move(face_node));
        }

        auto model = vn::make_shared<vn::models::Model>();
        model->setRoot(0u);
        model->setNodes(std::move(nodes));
        model->setMeshes(std::move(entries));
        return model;
    }
    catch (const std::exception&) {
        return {}; // allocation failure is "no model", the same answer as no backend
    }
}

vn::sptr<vn::models::TriangleMesh>
tessellateToMesh(const vn::models::BrepShape& shape, const TessellationOptions& options)
{
    try {
        // Edges: `models` has no curve geometry yet, so `options.edges` contributes nothing today.
        if (!options.faces) {
            return {};
        }
        const std::vector<detail::FaceTriangulation> faces = detail::tessellateFaces(shape, options);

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
        vn::models::Vec3fArray   positions;
        vn::models::UInt32Array  indices;
        vn::models::Vec3fArray   normals;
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
