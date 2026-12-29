#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/math/Math.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Ellipsoid.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#if defined(VN_BREP_TEST_HAS_OCCT)
#    include <BRepBuilderAPI_MakeFace.hxx>
#    include <BRepPrimAPI_MakeSphere.hxx>
#    include <BRep_Builder.hxx>
#    include <BRep_Tool.hxx>
#    include <Geom_Surface.hxx>
#    include <Poly_Triangle.hxx>
#    include <Poly_Triangulation.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopoDS_Compound.hxx>
#    include <TopoDS_Face.hxx>
#    include <gp_Dir.hxx>
#    include <gp_Pln.hxx>
#    include <gp_Pnt.hxx>
#    include <gp_Pnt2d.hxx>
#    include <gp_Trsf.hxx>
#    include <gp_Vec.hxx>

#    include "FaceSanitizer.hpp"
#    include "FaceTessellation.hpp"
#endif

using vn::brep::hasBackend;
using vn::brep::tessellateToMesh;

namespace
{

/// How far a normal's length may sit from 1.
constexpr float kUnitNormalTolerance = 1.0e-4f;

/// One entry's mesh as a triangle mesh.
const vn::models::TriangleMesh& triangleMeshOf(const vn::models::Model::Entry& entry)
{
    return vn::obj_cast<vn::models::TriangleMesh>(*entry.mesh);
}

/// One entry's mesh as a line mesh.
const vn::models::LineMesh& lineMeshOf(const vn::models::Model::Entry& entry)
{
    return vn::obj_cast<vn::models::LineMesh>(*entry.mesh);
}

/// A one-body assembly projection, exposing the generic model and the body's topology map.
struct SingleBodyProjection {
    vn::sptr<vn::brep::TessellatedAssembly> value;
    const vn::models::Model*                model{ nullptr };
    const vn::brep::TopologyMap*            topology{ nullptr };
};

/// Projects one BrepShape through the structured assembly path as a one-part, one-body, one-occurrence product.
SingleBodyProjection projectOneBody(const vn::sptr<vn::models::BrepShape>& shape,
                                    const vn::brep::TessellationOptions& options = {})
{
    SingleBodyProjection result;
    if (shape == nullptr) {
        return result;
    }
    const auto body = vn::brep::makeBody(vn::brep::BodyId(1u), shape);
    if (body == nullptr) {
        return result;
    }
    const auto part = vn::make_shared<vn::brep::Part>(vn::brep::PartId(1u), shape->name(),
                                                       std::vector<vn::sptr<const vn::brep::Body>>{ body });
    vn::brep::Occurrence occurrence;
    occurrence.id     = vn::brep::OccurrenceId(1u);
    occurrence.name   = shape->name();
    occurrence.target = part->id();
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      vn::brep::AssemblyId(1u), vn::String::fromUtf8("root"), std::vector<vn::brep::Occurrence>{ occurrence });
    std::vector<vn::sptr<const vn::brep::Part>>                  parts{ part };
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>>    definitions{ root };
    const auto assembly = vn::make_shared<vn::brep::Assembly>(root->id(), std::move(definitions), std::move(parts));
    result.value = vn::brep::tessellateToAssembly(*assembly, options);
    if (result.value != nullptr) {
        result.model = result.value->model.get();
        if (result.value->topology != nullptr && !result.value->topology->bodies().empty()) {
            result.topology = result.value->topology->bodies().front().topology_map.get();
        }
    }
    return result;
}

} // namespace

TEST(Tessellation, aBuildWithoutABackendProducesNoMesh)
{
    if (hasBackend()) {
        GTEST_SKIP() << "this build has the backend";
    }

    const vn::models::BrepShape shape;
    EXPECT_FALSE(tessellateToMesh(shape));
}

TEST(Tessellation, aSolidWithoutAShapeProducesNoMesh)
{
    const vn::models::BrepShape shape;
    EXPECT_FALSE(tessellateToMesh(shape));
}

TEST(Tessellation, aBoxTessellatesIntoTwelveTrianglesWithUnitNormals)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_NE(solid.get(), nullptr);

    const auto mesh = tessellateToMesh(*solid);
    ASSERT_NE(mesh.get(), nullptr);

    // A box is six flat faces, two triangles each, and the per-face vertices stay unwelded (six faces of four
    // corners). The normals are produced because the default options ask for them.
    EXPECT_EQ(mesh->triangleCount(), 12u);
    EXPECT_EQ(mesh->vertexCount(), 24u);
    ASSERT_EQ(mesh->normals().size(), mesh->vertexCount());

    for (const auto& normal : mesh->normals()) {
        EXPECT_NEAR(std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z), 1.0f, kUnitNormalTolerance);
    }
}

TEST(Tessellation, aCurvedFaceNormalFollowsItsSurfaceNotItsTriangles)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    // The ellipsoid is a B-spline face: its exact surface normal is the ellipsoid gradient at the node, and the
    // triangulation is coarse enough that averaging incident triangle normals would tilt far away from it.
    constexpr float kA = 10.0f;
    constexpr float kB = 6.0f;
    constexpr float kC = 4.0f;
    const auto      solid = vn::brep::makeBrep(vn::models::Ellipsoid(kA, kB, kC));
    ASSERT_TRUE(solid);

    const auto mesh = tessellateToMesh(*solid);
    ASSERT_TRUE(mesh);
    ASSERT_EQ(mesh->normals().size(), mesh->vertexCount());

    float worst_dot = 1.0f;
    for (std::size_t vertex = 0u; vertex < mesh->vertexCount(); ++vertex) {
        const vn::math::Vec3f& position = mesh->positions()[vertex];
        const vn::math::Vec3f& normal   = mesh->normals()[vertex];
        vn::math::Vec3f        expected(position.x / (kA * kA), position.y / (kB * kB), position.z / (kC * kC));
        expected = expected.normalized();
        const float dot = normal.x * expected.x + normal.y * expected.y + normal.z * expected.z;
        worst_dot       = std::min(worst_dot, dot);
    }
    EXPECT_GE(worst_dot, 0.999f)
      << "a node normal must come from the surface, not from the incident triangles; worst dot " << worst_dot;
}

TEST(Tessellation, aSmallCurvedFaceStillFollowsTheAngularDeflection)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    // The default linear deflection (1.0) dwarfs a 0.01-radius cylinder. OCCT derives MinSize as 0.1 * Deflection
    // unless the caller states one, which stops the 4-point-minimum circle at four segments and leaves angular
    // deflection unfulfilled; the twist-looking smooth shading on such a shaft is the coarse mesh, not its geometry.
    constexpr float kRadius = 0.01f;
    constexpr float kHeight = 0.04f;
    const auto      solid   = vn::brep::makeBrep(vn::models::Cylinder(kRadius, kHeight));
    ASSERT_TRUE(solid);

    const vn::brep::TessellationOptions options;
    ASSERT_GT(options.deflection, static_cast<double>(kRadius));
    const auto mesh = tessellateToMesh(*solid, options);
    ASSERT_TRUE(mesh);

    std::vector<double> angles;
    for (const vn::math::Vec3f& position : mesh->positions()) {
        const double radius = std::hypot(static_cast<double>(position.x), static_cast<double>(position.y));
        if (std::abs(radius - kRadius) <= static_cast<double>(kRadius) * 1.0e-3) {
            angles.push_back(std::atan2(static_cast<double>(position.y), static_cast<double>(position.x)));
        }
    }
    ASSERT_GE(angles.size(), 2u) << "the cylinder's curved wall must contribute nodes";
    std::sort(angles.begin(), angles.end());
    angles.erase(std::unique(angles.begin(), angles.end(),
                             [](double left, double right) { return std::abs(left - right) < 1.0e-4; }),
                 angles.end());

    double largest_gap = 0.0;
    for (std::size_t index = 0u; index < angles.size(); ++index) {
        const double next = index + 1u < angles.size() ? angles[index + 1u] : angles.front() + 2.0 * vn::math::PI;
        largest_gap       = std::max(largest_gap, next - angles[index]);
    }
    EXPECT_LE(largest_gap, options.angle + 1.0e-3)
      << "a small face must still honour the angular deflection; largest angular step " << largest_gap;
}

TEST(Tessellation, aSecondRequestRemeshesInsteadOfReusingAnAttachedTriangulation)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    // A STEP file can carry a triangulation of its own, and OpenCASCADE keeps an attached triangulation whose
    // deflection looks adequate even when a later request asks for a different angle. A fresh request must rebuild
    // from the faces instead of displaying the earlier or imported mesh with its stale normals.
    const auto solid = vn::brep::makeBrep(vn::models::Cylinder(10.0f, 20.0f));
    ASSERT_TRUE(solid);

    vn::brep::TessellationOptions coarse_options;
    coarse_options.deflection = 1.0;
    coarse_options.angle      = 1.5;
    const auto coarse_mesh = tessellateToMesh(*solid, coarse_options);
    ASSERT_TRUE(coarse_mesh);

    vn::brep::TessellationOptions fine_options = coarse_options;
    fine_options.angle                         = 0.05;
    const auto remeshed = tessellateToMesh(*solid, fine_options);
    ASSERT_TRUE(remeshed);

    const auto fresh_solid = vn::brep::makeBrep(vn::models::Cylinder(10.0f, 20.0f));
    ASSERT_TRUE(fresh_solid);
    const auto fresh_mesh = tessellateToMesh(*fresh_solid, fine_options);
    ASSERT_TRUE(fresh_mesh);

    EXPECT_GT(remeshed->triangleCount(), coarse_mesh->triangleCount());
    EXPECT_EQ(remeshed->triangleCount(), fresh_mesh->triangleCount());
    EXPECT_EQ(remeshed->vertexCount(), fresh_mesh->vertexCount());
}

TEST(Tessellation, aBoxProjectsIntoBoundedFaceChunksAndATopologyMap)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    vn::models::Box box(2.0f, 4.0f, 6.0f);
    box.setName(vn::String::fromUtf8("part"));
    const auto solid = vn::brep::makeBrep(box);
    ASSERT_NE(solid.get(), nullptr);

    const auto result = projectOneBody(solid);
    ASSERT_TRUE(result.value);
    ASSERT_NE(result.model, nullptr);
    ASSERT_NE(result.topology, nullptr);

    const vn::models::Model&             model = *result.model;
    const vn::brep::TopologyMap&         map   = *result.topology;

    // The root assembly node has one part occurrence; the occurrence refers to the bounded chunk entries.
    ASSERT_EQ(model.root(), 0u);
    ASSERT_EQ(model.nodes().size(), 2u);
    EXPECT_TRUE(model.nodes()[0].meshes.empty());
    ASSERT_EQ(model.nodes()[0].children.size(), 1u);
    EXPECT_EQ(model.nodes()[0].children[0], 1u);
    const vn::models::Model::Node& part_node = model.nodes()[1];
    EXPECT_EQ(part_node.name.as_std_str(), std::string("part"));
    EXPECT_TRUE(part_node.transform.isIdentity());
    EXPECT_TRUE(part_node.children.empty());
    ASSERT_EQ(part_node.meshes.size(), model.meshes().size());
    EXPECT_LT(part_node.meshes.size(), 6u) << "a box's six faces share bounded chunk entries";

    std::size_t total_triangles = 0u;
    for (const vn::models::Model::Entry& entry : model.meshes()) {
        EXPECT_EQ(entry.material, nullptr);
        ASSERT_TRUE(entry.mesh);
        const vn::models::TriangleMesh& mesh = triangleMeshOf(entry);
        EXPECT_GT(mesh.triangleCount(), 0u);
        ASSERT_EQ(mesh.normals().size(), mesh.vertexCount());
        for (const auto& normal : mesh.normals()) {
            EXPECT_NEAR(std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z), 1.0f, kUnitNormalTolerance);
        }
        for (const std::uint32_t index : mesh.indices()) {
            EXPECT_LT(index, mesh.vertexCount());
        }
        total_triangles += mesh.triangleCount();
    }
    EXPECT_EQ(total_triangles, 12u);

    // The topology map covers every face and every edge of the solid even when edges were not requested.
    EXPECT_EQ(map.faceCount(), 6u);
    EXPECT_EQ(map.edgeCount(), 12u);

    std::vector<bool> entry_triangle_seen(model.meshes().size(), false);
    for (std::uint32_t face = 0u; face < map.faceCount(); ++face) {
        const vn::brep::ElementRecord& record = map.face(face);
        ASSERT_TRUE(record.span.has_value()) << "every box face is tessellated";
        const vn::brep::ElementSpan& span = *record.span;
        ASSERT_LT(span.entry, model.meshes().size());
        EXPECT_EQ(span.count, 2u);
        const vn::models::TriangleMesh& mesh = triangleMeshOf(model.meshes()[span.entry]);
        ASSERT_LE(static_cast<std::size_t>(span.first_ordinal) + span.count, mesh.triangleCount());
        EXPECT_TRUE(span.bounds.isValid());
        entry_triangle_seen[span.entry] = true;
    }
    for (const bool seen : entry_triangle_seen) {
        EXPECT_TRUE(seen);
    }
    for (std::uint32_t edge = 0u; edge < map.edgeCount(); ++edge) {
        EXPECT_FALSE(map.edge(edge).span.has_value()) << "edges were not requested, so the record carries no span";
    }
}

TEST(Tessellation, theOptionsReachEveryFaceChunk)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_TRUE(solid);

    const vn::brep::TessellationOptions options{ 0.1, 0.5, false };
    const auto                          result = projectOneBody(solid, options);
    ASSERT_TRUE(result.value);
    ASSERT_NE(result.model, nullptr);
    ASSERT_NE(result.topology, nullptr);
    ASSERT_FALSE(result.model->meshes().empty());

    for (const vn::models::Model::Entry& entry : result.model->meshes()) {
        ASSERT_TRUE(entry.mesh);
        const vn::models::TriangleMesh& face = triangleMeshOf(entry);
        EXPECT_TRUE(face.normals().empty());
    }
    EXPECT_EQ(result.topology->faceCount(), 6u);
}

TEST(Tessellation, withoutFacesAndEdgesNothingIsProduced)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_TRUE(solid);

    vn::brep::TessellationOptions options;
    options.faces = false;
    options.edges = false;

    EXPECT_FALSE(projectOneBody(solid, options).value) << "both element families were declined";
    EXPECT_FALSE(tessellateToMesh(*solid, options));
}

TEST(Tessellation, anEdgeRequestProducesLineChunksAndEdgeSpans)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_TRUE(solid);

    vn::brep::TessellationOptions options;
    options.edges = true;

    const auto result = projectOneBody(solid, options);
    ASSERT_TRUE(result.value);
    ASSERT_NE(result.model, nullptr);
    ASSERT_NE(result.topology, nullptr);
    const vn::models::Model&     model = *result.model;
    const vn::brep::TopologyMap& map   = *result.topology;

    EXPECT_EQ(map.faceCount(), 6u);
    EXPECT_EQ(map.edgeCount(), 12u);
    EXPECT_EQ(model.nodes().size(), 2u);
    ASSERT_EQ(model.nodes()[1].meshes.size(), model.meshes().size());

    std::size_t box_segments = 0u;
    std::vector<bool> entry_spanned(model.meshes().size(), false);
    for (std::uint32_t edge = 0u; edge < map.edgeCount(); ++edge) {
        const vn::brep::ElementRecord& record = map.edge(edge);
        ASSERT_TRUE(record.span.has_value()) << "the box edge produced a polyline segment";
        const vn::brep::ElementSpan& span = *record.span;
        ASSERT_LT(span.entry, model.meshes().size());
        const vn::models::LineMesh& line = lineMeshOf(model.meshes()[span.entry]);
        EXPECT_EQ(line.shapeType(), vn::models::ShapeType::LineMesh);
        ASSERT_LE(static_cast<std::size_t>(span.first_ordinal) + span.count, line.segmentCount());
        EXPECT_TRUE(span.bounds.isValid());
        entry_spanned[span.entry] = true;
        box_segments += span.count;
    }
    EXPECT_EQ(box_segments, 12u) << "a box has twelve straight edges, one segment each";

    for (std::size_t entry_index = 0u; entry_index < model.meshes().size(); ++entry_index) {
        const vn::models::Model::Entry& entry = model.meshes()[entry_index];
        if (entry.mesh->shapeType() == vn::models::ShapeType::LineMesh) {
            EXPECT_TRUE(entry_spanned[entry_index]);
            const vn::models::LineMesh& line = lineMeshOf(entry);
            EXPECT_TRUE(line.isValid());
            EXPECT_EQ(line.indices().size() % 2u, 0u);
            ASSERT_EQ(line.normals().size(), line.positions().size());
        }
        else {
            EXPECT_EQ(entry.mesh->shapeType(), vn::models::ShapeType::TriangleMesh);
        }
    }

    const auto mesh = tessellateToMesh(*solid, options);
    ASSERT_TRUE(mesh);
    EXPECT_EQ(mesh->triangleCount(), 12u) << "the triangle-only entry point still serializes faces";
}

TEST(Tessellation, anEdgeOnlyRequestProducesLineGeometryAndKeepsAllElementRecords)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_TRUE(solid);

    vn::brep::TessellationOptions options;
    options.faces = false;
    options.edges = true;

    const auto result = projectOneBody(solid, options);
    ASSERT_TRUE(result.value);
    ASSERT_NE(result.model, nullptr);
    ASSERT_NE(result.topology, nullptr);
    EXPECT_EQ(result.topology->faceCount(), 6u);
    EXPECT_EQ(result.topology->edgeCount(), 12u);
    for (std::uint32_t face = 0u; face < result.topology->faceCount(); ++face) {
        EXPECT_FALSE(result.topology->face(face).span.has_value());
    }
    ASSERT_FALSE(result.model->meshes().empty());
    for (const vn::models::Model::Entry& entry : result.model->meshes()) {
        ASSERT_TRUE(entry.mesh);
        EXPECT_EQ(entry.mesh->shapeType(), vn::models::ShapeType::LineMesh);
    }
    EXPECT_FALSE(tessellateToMesh(*solid, options)) << "a line-only result has no triangles to serialize";
}

TEST(Tessellation, anEdgeOnlyRequestHonorsAngularDeflectionOnSmallCurves)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    // Edge-only requests discretize the curves directly instead of copying a face mesh boundary. They must honour
    // the angular tolerance too, or a small circle collapses to a coarse polygon when linear deflection is large.
    constexpr float kRadius = 0.01f;
    constexpr float kHeight = 0.04f;
    const auto      solid   = vn::brep::makeBrep(vn::models::Cylinder(kRadius, kHeight));
    ASSERT_TRUE(solid);

    vn::brep::TessellationOptions options;
    options.faces = false;
    options.edges = true;
    ASSERT_GT(options.deflection, static_cast<double>(kRadius));

    const auto result = projectOneBody(solid, options);
    ASSERT_TRUE(result.value);
    ASSERT_NE(result.model, nullptr);

    std::vector<double> angles;
    for (const vn::models::Model::Entry& entry : result.model->meshes()) {
        if (!entry.mesh || entry.mesh->shapeType() != vn::models::ShapeType::LineMesh) {
            continue;
        }
        const vn::models::LineMesh& line = lineMeshOf(entry);
        for (const vn::math::Vec3f& position : line.positions()) {
            const double radius = std::hypot(static_cast<double>(position.x), static_cast<double>(position.y));
            if (std::abs(radius - kRadius) <= static_cast<double>(kRadius) * 1.0e-3) {
                angles.push_back(std::atan2(static_cast<double>(position.y), static_cast<double>(position.x)));
            }
        }
    }
    ASSERT_GE(angles.size(), 2u);
    std::sort(angles.begin(), angles.end());
    angles.erase(std::unique(angles.begin(), angles.end(),
                             [](double left, double right) { return std::abs(left - right) < 1.0e-4; }),
                 angles.end());

    double largest_gap = 0.0;
    for (std::size_t index = 0u; index < angles.size(); ++index) {
        const double next = index + 1u < angles.size() ? angles[index + 1u] : angles.front() + 2.0 * vn::math::PI;
        largest_gap       = std::max(largest_gap, next - angles[index]);
    }
    EXPECT_LE(largest_gap, options.angle + 1.0e-3) << "largest angular step " << largest_gap;
}

TEST(Tessellation, edgesCoincideWithTessellatedFaceBoundaries)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a curved solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Cylinder(10.0f, 20.0f));
    ASSERT_NE(solid.get(), nullptr);

    vn::brep::TessellationOptions options;
    options.deflection = 1.0;
    options.angle      = 0.5;
    options.edges      = true;

    const auto result = projectOneBody(solid, options);
    ASSERT_TRUE(result.value);
    ASSERT_NE(result.model, nullptr);
    ASSERT_NE(result.topology, nullptr);

    const vn::models::Model&     model = *result.model;
    const vn::brep::TopologyMap& map   = *result.topology;

    const auto same_point = [](const vn::math::Vec3f& left, const vn::math::Vec3f& right) {
        const float dx = left.x - right.x;
        const float dy = left.y - right.y;
        const float dz = left.z - right.z;
        return dx * dx + dy * dy + dz * dz <= 1.0e-6f;
    };

    std::vector<std::pair<vn::math::Vec3f, vn::math::Vec3f>> face_segments;
    for (std::uint32_t face = 0u; face < map.faceCount(); ++face) {
        const vn::brep::ElementRecord& record = map.face(face);
        ASSERT_TRUE(record.span.has_value());
        const vn::brep::ElementSpan&   span = *record.span;
        const vn::models::TriangleMesh& mesh = triangleMeshOf(model.meshes()[span.entry]);
        const std::span<const vn::math::Vec3f> positions = mesh.positions();
        for (std::uint32_t offset = 0u; offset < span.count; ++offset) {
            const auto triangle = mesh.triangleAt(static_cast<std::size_t>(span.first_ordinal) + offset);
            ASSERT_TRUE(triangle.has_value());
            const vn::math::Vec3f& a = positions[(*triangle)[0]];
            const vn::math::Vec3f& b = positions[(*triangle)[1]];
            const vn::math::Vec3f& c = positions[(*triangle)[2]];
            face_segments.emplace_back(a, b);
            face_segments.emplace_back(b, c);
            face_segments.emplace_back(c, a);
        }
    }

    std::size_t checked_segments   = 0u;
    std::size_t mismatched_segments = 0u;
    for (std::uint32_t edge = 0u; edge < map.edgeCount(); ++edge) {
        const vn::brep::ElementRecord& record = map.edge(edge);
        ASSERT_TRUE(record.span.has_value());
        const vn::brep::ElementSpan& span = *record.span;
        const vn::models::LineMesh&  line = lineMeshOf(model.meshes()[span.entry]);
        const std::span<const vn::math::Vec3f> positions = line.positions();
        for (std::uint32_t offset = 0u; offset < span.count; ++offset) {
            const auto segment = line.segmentAt(static_cast<std::size_t>(span.first_ordinal) + offset);
            ASSERT_TRUE(segment.has_value());
            const vn::math::Vec3f& first  = positions[(*segment)[0]];
            const vn::math::Vec3f& second = positions[(*segment)[1]];
            ++checked_segments;
            const bool lies_on_face_boundary = std::any_of(
              face_segments.begin(), face_segments.end(), [&](const auto& face_segment) {
                  return (same_point(first, face_segment.first) && same_point(second, face_segment.second)) ||
                         (same_point(first, face_segment.second) && same_point(second, face_segment.first));
              });
            if (!lies_on_face_boundary) {
                ++mismatched_segments;
            }
        }
    }

    EXPECT_GT(checked_segments, static_cast<std::size_t>(map.edgeCount()))
      << "the cylinder's curved edges must be discretized into multiple segments";
    EXPECT_EQ(mismatched_segments, 0u)
      << "each rendered edge segment must coincide with an edge of the tessellated face mesh";
}

TEST(TopologyMapTest, MatchesSpanRangesAgainstThePairedModel)
{
    auto triangle = vn::make_shared<vn::models::TriangleMesh>();
    triangle->setPositions({ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } });
    triangle->setIndices({ 0u, 1u, 2u });
    auto line = vn::make_shared<vn::models::LineMesh>();
    line->setPositions({ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f } });
    line->setIndices({ 0u, 1u });

    vn::models::Model model;
    vn::models::Model::Entry face_entry;
    face_entry.mesh = triangle;
    vn::models::Model::Entry edge_entry;
    edge_entry.mesh = line;
    model.setMeshes({ face_entry, edge_entry });

    const auto spanned = [](std::uint32_t entry, std::uint32_t first, std::uint32_t count) {
        vn::brep::ElementRecord record;
        record.span = vn::brep::ElementSpan{ entry, first, count, vn::geom::spatial::Aabbf(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f) };
        return record;
    };
    std::vector<vn::brep::ElementRecord> good_faces = { spanned(0u, 0u, 1u), vn::brep::ElementRecord{} };
    std::vector<vn::brep::ElementRecord> good_edges = { spanned(1u, 0u, 1u), vn::brep::ElementRecord{} };
    EXPECT_TRUE(vn::brep::TopologyMap(good_faces, good_edges).matchesModel(model));

    EXPECT_FALSE(vn::brep::TopologyMap({ spanned(0u, 0u, 2u) }, {}).matchesModel(model)) << "span past the triangle count";
    EXPECT_FALSE(vn::brep::TopologyMap({ spanned(0u, 0u, 0u) }, {}).matchesModel(model)) << "a span needs a non-zero count";
    EXPECT_FALSE(vn::brep::TopologyMap({ spanned(2u, 0u, 1u) }, {}).matchesModel(model)) << "entry index outside the model";
    EXPECT_FALSE(vn::brep::TopologyMap({}, { spanned(1u, 0u, 2u) }).matchesModel(model)) << "span past the segment count";
    EXPECT_FALSE(vn::brep::TopologyMap({ spanned(1u, 0u, 1u) }, {}).matchesModel(model)) << "a face span cannot address line geometry";
}

TEST(Tessellation, AssemblyTopologyMatchesEntriesPerPartAndResolvesEachBody)
{
    auto triangle = vn::make_shared<vn::models::TriangleMesh>();
    triangle->setPositions({ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } });
    triangle->setIndices({ 0u, 1u, 2u });

    vn::models::Model model;
    std::vector<vn::models::Model::Entry> entries(3u);
    for (vn::models::Model::Entry& entry : entries) {
        entry.mesh = triangle;
    }
    model.setMeshes(std::move(entries));
    model.setRoot(0u);

    vn::models::Model::Node root;
    root.children = { 1u, 2u };
    vn::models::Model::Node first_part;
    first_part.meshes = { 0u, 1u };
    vn::models::Model::Node second_part;
    second_part.meshes = { 2u };
    model.setNodes({ root, first_part, second_part });

    const auto empty_map = vn::make_shared<vn::brep::TopologyMap>();
    std::vector<vn::brep::AssemblyBodyRecord> bodies(3u);
    bodies[0].part = vn::brep::PartId(1u);
    bodies[0].body = vn::brep::BodyId(1u);
    bodies[0].topology_map = empty_map;
    bodies[0].entries = { 0u };
    bodies[1].part = vn::brep::PartId(1u);
    bodies[1].body = vn::brep::BodyId(2u);
    bodies[1].topology_map = empty_map;
    bodies[1].entries = { 1u };
    bodies[2].part = vn::brep::PartId(2u);
    bodies[2].body = vn::brep::BodyId(1u);
    bodies[2].topology_map = empty_map;
    bodies[2].entries = { 2u };

    std::vector<vn::brep::AssemblyNodeRecord> nodes(3u);
    nodes[0].path = vn::brep::OccurrencePath{};
    nodes[1].path = vn::brep::OccurrencePath{ { vn::brep::OccurrenceId(1u) } };
    nodes[1].part = vn::brep::PartId(1u);
    nodes[2].path = vn::brep::OccurrencePath{ { vn::brep::OccurrenceId(2u) } };
    nodes[2].part = vn::brep::PartId(2u);

    const vn::brep::AssemblyTopology topology(std::move(bodies), std::move(nodes));
    EXPECT_TRUE(topology.matchesModel(model));
    EXPECT_EQ(topology.bodyForNodeEntry(1u, 0u), &topology.bodies()[0]);
    EXPECT_EQ(topology.bodyForNodeEntry(1u, 1u), &topology.bodies()[1]);
    EXPECT_EQ(topology.bodyForNodeEntry(2u, 2u), &topology.bodies()[2]);
    EXPECT_EQ(topology.bodyForNodeEntry(1u, 2u), nullptr);
    EXPECT_EQ(topology.bodyForNodeEntry(2u, 0u), nullptr);
    EXPECT_EQ(topology.bodyForNodeEntry(0u, 0u), nullptr);
    EXPECT_EQ(topology.bodyForNodeEntry(3u, 0u), nullptr);

    vn::models::Model wrong = model;
    std::vector<vn::models::Model::Node> wrong_nodes = wrong.nodes();
    wrong_nodes[1].meshes = { 1u, 0u };
    wrong.setNodes(std::move(wrong_nodes));
    EXPECT_FALSE(topology.matchesModel(wrong)) << "a part node must list its bodies' entries in record order";
}

TEST(Tessellation, AssemblyTopologyAcceptsOnlyEachBodysOwnAbsoluteEntries)
{
    auto triangle = vn::make_shared<vn::models::TriangleMesh>();
    triangle->setPositions({
      { 0.0f, 0.0f, 0.0f },
      { 1.0f, 0.0f, 0.0f },
      { 0.0f, 1.0f, 0.0f }
    });
    triangle->setIndices({ 0u, 1u, 2u });

    vn::models::Model                     model;
    std::vector<vn::models::Model::Entry> entries(4u);
    for (vn::models::Model::Entry& entry : entries) {
        entry.mesh = triangle;
    }
    model.setMeshes(std::move(entries));
    model.setRoot(0u);

    vn::models::Model::Node root;
    root.children = { 1u, 2u };
    vn::models::Model::Node first_part;
    first_part.meshes = { 0u, 1u };
    vn::models::Model::Node second_part;
    second_part.meshes = { 2u, 3u };
    model.setNodes({ root, first_part, second_part });

    const auto map_with_faces = [](std::initializer_list<std::uint32_t> face_entries) {
        std::vector<vn::brep::ElementRecord> faces;
        faces.reserve(face_entries.size());
        for (const std::uint32_t entry : face_entries) {
            vn::brep::ElementRecord record;
            record.span = vn::brep::ElementSpan{ entry, 0u, 1u, vn::geom::spatial::Aabbf(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f) };
            faces.push_back(record);
        }
        return vn::make_shared<vn::brep::TopologyMap>(std::move(faces), std::vector<vn::brep::ElementRecord>{});
    };

    std::vector<vn::brep::AssemblyBodyRecord> bodies(3u);
    bodies[0].part         = vn::brep::PartId(1u);
    bodies[0].body         = vn::brep::BodyId(1u);
    bodies[0].topology_map = map_with_faces({ 0u });
    bodies[0].entries      = { 0u };
    bodies[1].part         = vn::brep::PartId(1u);
    bodies[1].body         = vn::brep::BodyId(2u);
    bodies[1].topology_map = map_with_faces({ 1u });
    bodies[1].entries      = { 1u };
    bodies[2].part         = vn::brep::PartId(2u);
    bodies[2].body         = vn::brep::BodyId(1u);
    bodies[2].topology_map = map_with_faces({ 2u, 3u });
    bodies[2].entries      = { 2u, 3u };

    std::vector<vn::brep::AssemblyNodeRecord> nodes(3u);
    nodes[0].path = vn::brep::OccurrencePath{};
    nodes[1].path = vn::brep::OccurrencePath{ { vn::brep::OccurrenceId(1u) } };
    nodes[1].part = vn::brep::PartId(1u);
    nodes[2].path = vn::brep::OccurrencePath{ { vn::brep::OccurrenceId(2u) } };
    nodes[2].part = vn::brep::PartId(2u);

    EXPECT_TRUE(vn::brep::AssemblyTopology(bodies, nodes).matchesModel(model));

    std::vector<vn::brep::AssemblyBodyRecord> wrong_same_part = bodies;
    wrong_same_part[0].topology_map                           = map_with_faces({ 1u });
    EXPECT_FALSE(vn::brep::AssemblyTopology(std::move(wrong_same_part), nodes).matchesModel(model))
        << "a body record cannot address another body's entry inside the same part";

    std::vector<vn::brep::AssemblyBodyRecord> wrong_other_part = bodies;
    wrong_other_part[0].topology_map                           = map_with_faces({ 2u });
    EXPECT_FALSE(vn::brep::AssemblyTopology(std::move(wrong_other_part), nodes).matchesModel(model)) << "a body record cannot address another part's entry";

    std::vector<vn::brep::AssemblyBodyRecord> mixed_ownership = bodies;
    mixed_ownership[1].topology_map                           = map_with_faces({ 0u, 1u });
    EXPECT_FALSE(vn::brep::AssemblyTopology(std::move(mixed_ownership), nodes).matchesModel(model))
        << "every face record must name an entry owned by its own body";
}

TEST(Tessellation, aCurvedFaceKeepsItsChunkAndTopologySpansAcrossRuns)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    // A cylinder has one curved side and two caps: the faces differ in triangle count, and extraction runs over
    // bounded face ranges. A block that landed in another face's slot or an order out of face order would show as a
    // different mesh or different span between runs.
    const auto solid = vn::brep::makeBrep(vn::models::Cylinder(2.0f, 5.0f));
    ASSERT_TRUE(solid);

    const auto reference = projectOneBody(solid);
    ASSERT_TRUE(reference.value);
    ASSERT_NE(reference.model, nullptr);
    ASSERT_NE(reference.topology, nullptr);
    ASSERT_FALSE(reference.model->meshes().empty());
    EXPECT_EQ(reference.topology->faceCount(), 3u);

    for (int run = 0; run < 8; ++run) {
        const auto model = projectOneBody(solid);
        ASSERT_TRUE(model.value);
        ASSERT_NE(model.model, nullptr);
        ASSERT_NE(model.topology, nullptr);
        ASSERT_EQ(model.model->meshes().size(), reference.model->meshes().size());
        EXPECT_EQ(model.topology->faceCount(), reference.topology->faceCount());
        EXPECT_EQ(model.topology->edgeCount(), reference.topology->edgeCount());

        for (std::size_t index = 0u; index < model.model->meshes().size(); ++index) {
            const vn::models::TriangleMesh& face     = triangleMeshOf(model.model->meshes()[index]);
            const vn::models::TriangleMesh& expected = triangleMeshOf(reference.model->meshes()[index]);
            ASSERT_EQ(face.vertexCount(), expected.vertexCount());
            ASSERT_EQ(face.triangleCount(), expected.triangleCount());

            const auto positions          = face.positions();
            const auto expected_positions = expected.positions();
            ASSERT_EQ(positions.size(), expected_positions.size());
            for (std::size_t vertex = 0u; vertex < positions.size(); ++vertex) {
                EXPECT_EQ(positions[vertex].x, expected_positions[vertex].x);
                EXPECT_EQ(positions[vertex].y, expected_positions[vertex].y);
                EXPECT_EQ(positions[vertex].z, expected_positions[vertex].z);
            }

            const auto indices          = face.indices();
            const auto expected_indices = expected.indices();
            ASSERT_EQ(indices.size(), expected_indices.size());
            for (std::size_t corner = 0u; corner < indices.size(); ++corner) {
                EXPECT_EQ(indices[corner], expected_indices[corner]);
            }
        }
        for (std::uint32_t face = 0u; face < reference.topology->faceCount(); ++face) {
            const auto& got      = model.topology->face(face);
            const auto& expected = reference.topology->face(face);
            ASSERT_EQ(got.span.has_value(), expected.span.has_value());
            if (got.span.has_value()) {
                EXPECT_EQ(got.span->entry, expected.span->entry);
                EXPECT_EQ(got.span->first_ordinal, expected.span->first_ordinal);
                EXPECT_EQ(got.span->count, expected.span->count);
            }
        }
    }
}

#if defined(VN_BREP_TEST_HAS_OCCT)

namespace
{

/**
 * @brief Builds a planar 10 x 10 face carrying a valid two-triangle triangulation.
 *
 * @return The face and its attached triangulation (in the face's local frame).
 */
std::pair<TopoDS_Face, Handle(Poly_Triangulation)> planarFaceWithTriangulation()
{
    BRepBuilderAPI_MakeFace maker(gp_Pln(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), -5.0, 5.0, -5.0, 5.0);
    TopoDS_Face           face = maker.Face();
    const Handle(Geom_Surface) surface = BRep_Tool::Surface(face);
    Handle(Poly_Triangulation) triangulation = new Poly_Triangulation(4, 2, true, false);
    const gp_Pnt2d corners[4] = { gp_Pnt2d(-4.0, -4.0), gp_Pnt2d(4.0, -4.0), gp_Pnt2d(4.0, 4.0), gp_Pnt2d(-4.0, 4.0) };
    for (int node = 1; node <= 4; ++node) {
        const gp_Pnt2d uv = corners[node - 1];
        triangulation->SetNode(node, surface->Value(uv.X(), uv.Y()));
        triangulation->SetUVNode(node, uv);
    }
    triangulation->SetTriangle(1, Poly_Triangle(1, 2, 3));
    triangulation->SetTriangle(2, Poly_Triangle(1, 3, 4));
    BRep_Builder builder;
    builder.UpdateFace(face, triangulation, true);
    TopLoc_Location            location;
    const Handle(Poly_Triangulation) attached = BRep_Tool::Triangulation(face, location);
    return { face, attached };
}

/**
 * @brief Runs the production chunk measure + direct-fill helpers on one test face.
 *
 * @param face      Face to measure and fill; borrowed and sanitized in place.
 * @param deflection Linear deflection used by the sizing sanitizer.
 * @param ok        Receives whether both the measure and the direct fill succeeded.
 * @return The filled positions, zero-based indices and normals.
 */
vn::brep::detail::FaceTriangulation fillTestChunk(const TopoDS_Face& face, const double deflection, bool& ok)
{
    vn::brep::detail::FaceTriangulation   result;
    vn::brep::detail::FaceSanitizeScratch sanitize_scratch;
    std::uint32_t                         nodes     = 0u;
    std::uint32_t                         triangles = 0u;
    vn::geom::spatial::Aabbf              bounds    = vn::geom::spatial::Aabbf::empty();
    if (!vn::brep::detail::measureFaceForChunk(face, deflection, sanitize_scratch, nodes, triangles, bounds)) {
        ok = false;
        return result;
    }
    vn::brep::detail::FaceChunkBuild chunk;
    chunk.positions.resize(nodes);
    chunk.indices.resize(static_cast<std::size_t>(triangles) * 3u);
    chunk.normals.resize(nodes);
    vn::brep::detail::FacePlacement placement;
    placement.node_count     = nodes;
    placement.triangle_count = triangles;
    std::vector<gp_XYZ> incident;
    ok               = vn::brep::detail::fillFaceChunkSlot(face, true, chunk, placement, incident);
    result.positions = std::move(chunk.positions);
    result.indices   = std::move(chunk.indices);
    result.normals   = std::move(chunk.normals);
    return result;
}

} // namespace

TEST(Tessellation, anUninitializedTriangulationNodeIsRepairedWithoutChangingCounts)
{
    auto [face, triangulation] = planarFaceWithTriangulation();
    ASSERT_FALSE(triangulation.IsNull());
    ASSERT_EQ(triangulation->NbNodes(), 4);
    ASSERT_EQ(triangulation->NbTriangles(), 2);
    const gp_Pnt anchor = triangulation->Node(1);

    // The shape an OCCT 8.0.2 BRepMesh slot left uninitialized holds: a huge finite point with a garbage UV, named by a
    // triangle (the node was used by triangle 2). It must neither keep poisoning the face bound nor survive as a vertex.
    triangulation->SetNode(4, gp_Pnt(1.0e18, -1.0e18, 0.0));
    triangulation->SetUVNode(4, gp_Pnt2d(-123.0, 456.0));

    EXPECT_TRUE(vn::brep::detail::sanitizeFaceTriangulation(face, triangulation, 0.1));
    EXPECT_EQ(triangulation->NbNodes(), 4);
    EXPECT_EQ(triangulation->NbTriangles(), 2);
    for (int node = 1; node <= 4; ++node) {
        const gp_Pnt point = triangulation->Node(node);
        EXPECT_TRUE(std::isfinite(point.X()) && std::isfinite(point.Y()) && std::isfinite(point.Z()));
        EXPECT_LE(std::fabs(point.X()), 5.5);
        EXPECT_LE(std::fabs(point.Y()), 5.5);
        EXPECT_LE(std::fabs(point.Z()), 0.5);
        const gp_Pnt2d uv = triangulation->UVNode(node);
        EXPECT_TRUE(std::isfinite(uv.X()) && std::isfinite(uv.Y()));
        EXPECT_LE(std::fabs(uv.X()), 5.5);
        EXPECT_LE(std::fabs(uv.Y()), 5.5);
    }
    // The repaired slot takes the anchor's point and UV; the triangle naming it collapses onto its own valid vertex.
    EXPECT_DOUBLE_EQ(triangulation->Node(4).X(), anchor.X());
    EXPECT_DOUBLE_EQ(triangulation->Node(4).Y(), anchor.Y());
    EXPECT_DOUBLE_EQ(triangulation->Node(4).Z(), anchor.Z());
    EXPECT_DOUBLE_EQ(triangulation->UVNode(4).X(), -4.0);
    EXPECT_DOUBLE_EQ(triangulation->UVNode(4).Y(), -4.0);
    int first = 0, second = 0, third = 0;
    triangulation->Triangle(2).Get(first, second, third);
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 3);
    EXPECT_EQ(third, 1);
    int untouched_a = 0, untouched_b = 0, untouched_c = 0;
    triangulation->Triangle(1).Get(untouched_a, untouched_b, untouched_c);
    EXPECT_EQ(untouched_a, 1);
    EXPECT_EQ(untouched_b, 2);
    EXPECT_EQ(untouched_c, 3);
    // A clean triangulation is not touched again.
    EXPECT_FALSE(vn::brep::detail::sanitizeFaceTriangulation(face, triangulation, 0.1));
}

TEST(Tessellation, aTriangulationNamingANodeOutsideItsListIsRepaired)
{
    auto [face, triangulation] = planarFaceWithTriangulation();
    ASSERT_FALSE(triangulation.IsNull());
    triangulation->SetTriangle(2, Poly_Triangle(1, 3, 7));

    EXPECT_TRUE(vn::brep::detail::sanitizeFaceTriangulation(face, triangulation, 0.1));
    EXPECT_EQ(triangulation->NbNodes(), 4);
    EXPECT_EQ(triangulation->NbTriangles(), 2);
    int first = 0, second = 0, third = 0;
    triangulation->Triangle(2).Get(first, second, third);
    EXPECT_GE(first, 1);
    EXPECT_LE(first, 4);
    EXPECT_GE(second, 1);
    EXPECT_LE(second, 4);
    EXPECT_GE(third, 1);
    EXPECT_LE(third, 4);
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 3);
    EXPECT_EQ(third, 1);
    EXPECT_FALSE(vn::brep::detail::sanitizeFaceTriangulation(face, triangulation, 0.1));
}

TEST(Tessellation, DirectFillWritesAtPlacementOffsetsAndRejectsCountMismatch)
{
    const auto [face, triangulation] = planarFaceWithTriangulation();
    ASSERT_FALSE(triangulation.IsNull());

    const vn::math::Vec3f sentinel(-99.0f, -98.0f, -97.0f);
    const auto            make_chunk = [&sentinel]() {
        vn::brep::detail::FaceChunkBuild chunk;
        chunk.positions.assign(8u, sentinel);
        chunk.indices.assign(10u, 0xFFFFFFFFu);
        chunk.normals.assign(8u, sentinel);
        return chunk;
    };
    const auto is_sentinel      = [&sentinel](const vn::math::Vec3f& value) { return value.x == sentinel.x && value.y == sentinel.y && value.z == sentinel.z; };
    const auto expect_untouched = [&is_sentinel](const vn::brep::detail::FaceChunkBuild& chunk) {
        for (const std::size_t index : { 0u, 1u, 6u, 7u }) {
            EXPECT_TRUE(is_sentinel(chunk.positions[index]));
            EXPECT_TRUE(is_sentinel(chunk.normals[index]));
        }
        for (const std::size_t index : { 0u, 1u, 2u, 9u }) {
            EXPECT_EQ(chunk.indices[index], 0xFFFFFFFFu);
        }
    };

    vn::brep::detail::FacePlacement placement;
    placement.chunk_index    = 0u;
    placement.position_base  = 2u;
    placement.index_base     = 3u;
    placement.normal_base    = 1u;
    placement.first_triangle = 0u;
    placement.node_count     = 4u;
    placement.triangle_count = 2u;

    vn::brep::detail::FaceChunkBuild chunk = make_chunk();
    std::vector<gp_XYZ>              incident;
    ASSERT_TRUE(vn::brep::detail::fillFaceChunkSlot(face, true, chunk, placement, incident));

    for (int node = 1; node <= 4; ++node) {
        const gp_Pnt           point = triangulation->Node(node);
        const vn::math::Vec3f& got   = chunk.positions[2u + static_cast<std::size_t>(node - 1)];
        EXPECT_FLOAT_EQ(got.x, static_cast<float>(point.X()));
        EXPECT_FLOAT_EQ(got.y, static_cast<float>(point.Y()));
        EXPECT_FLOAT_EQ(got.z, static_cast<float>(point.Z()));
    }
    const std::uint32_t expected_indices[] = { 2u, 3u, 4u, 2u, 4u, 5u };
    for (std::size_t corner = 0u; corner < 6u; ++corner) {
        EXPECT_EQ(chunk.indices[3u + corner], expected_indices[corner]);
    }
    for (int node = 1; node <= 4; ++node) {
        const vn::math::Vec3f& normal = chunk.normals[1u + static_cast<std::size_t>(node - 1)];
        EXPECT_NEAR(normal.x, 0.0f, 1.0e-5f);
        EXPECT_NEAR(normal.y, 0.0f, 1.0e-5f);
        EXPECT_NEAR(normal.z, 1.0f, 1.0e-5f);
    }
    EXPECT_TRUE(is_sentinel(chunk.positions[0u]));
    EXPECT_TRUE(is_sentinel(chunk.positions[6u]));
    EXPECT_TRUE(is_sentinel(chunk.normals[0u]));
    EXPECT_TRUE(is_sentinel(chunk.normals[5u]));
    EXPECT_EQ(chunk.indices[0u], 0xFFFFFFFFu);
    EXPECT_EQ(chunk.indices[9u], 0xFFFFFFFFu);

    // A planned/actual count mismatch is refused before any chunk byte is written, so no zero-filled triangles remain.
    vn::brep::detail::FacePlacement bad_nodes       = placement;
    bad_nodes.node_count                            = 5u;
    vn::brep::detail::FaceChunkBuild bad_node_chunk = make_chunk();
    EXPECT_FALSE(vn::brep::detail::fillFaceChunkSlot(face, true, bad_node_chunk, bad_nodes, incident));
    expect_untouched(bad_node_chunk);

    vn::brep::detail::FacePlacement bad_triangles       = placement;
    bad_triangles.triangle_count                        = 1u;
    vn::brep::detail::FaceChunkBuild bad_triangle_chunk = make_chunk();
    EXPECT_FALSE(vn::brep::detail::fillFaceChunkSlot(face, true, bad_triangle_chunk, bad_triangles, incident));
    expect_untouched(bad_triangle_chunk);
}

TEST(Tessellation, MeshedFacesSanitizeOnceWithReusedTaskScratch)
{
    auto [normal_face, normal_triangulation] = planarFaceWithTriangulation();
    auto [bad_face, bad_triangulation]       = planarFaceWithTriangulation();
    bad_triangulation->SetNode(4, gp_Pnt(1.0e18, -1.0e18, 0.0));
    bad_triangulation->SetUVNode(4, gp_Pnt2d(-123.0, 456.0));

    vn::brep::detail::FaceSanitizeScratch scratch;
    std::uint32_t                         nodes     = 0u;
    std::uint32_t                         triangles = 0u;
    vn::geom::spatial::Aabbf              bounds    = vn::geom::spatial::Aabbf::empty();
    ASSERT_TRUE(vn::brep::detail::measureFaceForChunk(normal_face, 0.1, scratch, nodes, triangles, bounds));
    EXPECT_EQ(scratch.calls, 1u);
    EXPECT_EQ(nodes, 4u);
    EXPECT_EQ(triangles, 2u);
    const std::uint8_t* const validity          = scratch.valid.data();
    const std::size_t         validity_capacity = scratch.valid.capacity();

    ASSERT_TRUE(vn::brep::detail::measureFaceForChunk(bad_face, 0.1, scratch, nodes, triangles, bounds));
    EXPECT_EQ(scratch.calls, 2u);
    EXPECT_EQ(scratch.valid.data(), validity);
    EXPECT_EQ(scratch.valid.capacity(), validity_capacity);
    const gp_Pnt repaired = bad_triangulation->Node(4);
    EXPECT_TRUE(std::isfinite(repaired.X()) && std::isfinite(repaired.Y()) && std::isfinite(repaired.Z()));
    EXPECT_LE(std::abs(repaired.X()), 5.5);
    EXPECT_LE(std::abs(repaired.Y()), 5.5);

    // The fill pass trusts the already sanitized face and does not invoke the sanitizer again.
    vn::brep::detail::FaceChunkBuild chunk;
    chunk.positions.resize(4u);
    chunk.indices.resize(6u);
    chunk.normals.resize(4u);
    vn::brep::detail::FacePlacement placement;
    placement.node_count     = 4u;
    placement.triangle_count = 2u;
    std::vector<gp_XYZ> incident;
    ASSERT_TRUE(vn::brep::detail::fillFaceChunkSlot(bad_face, true, chunk, placement, incident));
    EXPECT_EQ(scratch.calls, 2u);

    // The direct mesh path sanitizes each face once through its task-local scratch.
    vn::brep::detail::FaceExtractionScratch direct_scratch;
    ASSERT_TRUE(vn::brep::detail::extractFaceInto(normal_face, true, 0.1, direct_scratch));
    EXPECT_EQ(direct_scratch.sanitize.calls, 1u);
    const std::uint8_t* const direct_validity      = direct_scratch.sanitize.valid.data();
    auto [other_bad_face, other_bad_triangulation] = planarFaceWithTriangulation();
    other_bad_triangulation->SetNode(4, gp_Pnt(1.0e18, -1.0e18, 0.0));
    ASSERT_TRUE(vn::brep::detail::extractFaceInto(other_bad_face, true, 0.1, direct_scratch));
    EXPECT_EQ(direct_scratch.sanitize.calls, 2u);
    EXPECT_EQ(direct_scratch.sanitize.valid.data(), direct_validity);
}

TEST(Tessellation, MalformedAndNormalTriangulationsMatchAcrossDirectAndChunkPaths)
{
    constexpr double kDeflection = 0.1;
    for (const bool malformed : { false, true }) {
        auto [chunk_face, chunk_triangulation] = planarFaceWithTriangulation();
        if (malformed) {
            chunk_triangulation->SetNode(4, gp_Pnt(1.0e18, -1.0e18, 0.0));
            chunk_triangulation->SetUVNode(4, gp_Pnt2d(-123.0, 456.0));
        }
        bool                                      ok    = false;
        const vn::brep::detail::FaceTriangulation chunk = fillTestChunk(chunk_face, kDeflection, ok);
        ASSERT_TRUE(ok);

        auto [direct_face, direct_triangulation] = planarFaceWithTriangulation();
        if (malformed) {
            direct_triangulation->SetNode(4, gp_Pnt(1.0e18, -1.0e18, 0.0));
            direct_triangulation->SetUVNode(4, gp_Pnt2d(-123.0, 456.0));
        }
        vn::brep::detail::FaceExtractionScratch direct_scratch;
        ASSERT_TRUE(vn::brep::detail::extractFaceInto(direct_face, true, kDeflection, direct_scratch));
        const vn::brep::detail::FaceTriangulation& direct = direct_scratch.block;

        ASSERT_EQ(chunk.positions.size(), direct.positions.size());
        for (std::size_t index = 0u; index < chunk.positions.size(); ++index) {
            EXPECT_FLOAT_EQ(chunk.positions[index].x, direct.positions[index].x);
            EXPECT_FLOAT_EQ(chunk.positions[index].y, direct.positions[index].y);
            EXPECT_FLOAT_EQ(chunk.positions[index].z, direct.positions[index].z);
        }
        ASSERT_EQ(chunk.indices.size(), direct.indices.size());
        for (std::size_t index = 0u; index < chunk.indices.size(); ++index) {
            EXPECT_EQ(chunk.indices[index], direct.indices[index]);
        }
        ASSERT_EQ(chunk.normals.size(), direct.normals.size());
        for (std::size_t index = 0u; index < chunk.normals.size(); ++index) {
            EXPECT_FLOAT_EQ(chunk.normals[index].x, direct.normals[index].x);
            EXPECT_FLOAT_EQ(chunk.normals[index].y, direct.normals[index].y);
            EXPECT_FLOAT_EQ(chunk.normals[index].z, direct.normals[index].z);
        }
        if (malformed) {
            EXPECT_NEAR(chunk.positions[3u].x, -4.0f, 1.0e-5f);
            EXPECT_NEAR(chunk.positions[3u].y, -4.0f, 1.0e-5f);
        }
    }
}

TEST(Tessellation, DistantClustersLandInSeparateLocalFaceChunks)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a compound needs the backend to exist";
    }

    TopoDS_Compound compound;
    BRep_Builder    builder;
    builder.MakeCompound(compound);
    constexpr int kSphereCount = 36;
    for (int index = 0; index < kSphereCount; ++index) {
        const double x = (index % 2 == 0) ? -20.0 : 20.0;
        gp_Trsf      translation;
        translation.SetTranslation(gp_Vec(x, 0.0, 0.0));
        const TopoDS_Shape sphere = BRepPrimAPI_MakeSphere(0.25).Shape().Located(TopLoc_Location(translation));
        builder.Add(compound, sphere);
    }
    auto shape = vn::make_shared<vn::models::BrepShape>();
    shape->setShape(std::make_shared<const TopoDS_Shape>(compound));

    vn::brep::TessellationOptions options;
    options.angle           = 0.08;
    options.compute_normals = false;
    const auto result       = projectOneBody(shape, options);
    ASSERT_TRUE(result.value);
    ASSERT_NE(result.model, nullptr);

    std::size_t left_chunks  = 0u;
    std::size_t right_chunks = 0u;
    std::size_t face_entries = 0u;
    for (const vn::models::Model::Entry& entry : result.model->meshes()) {
        if (entry.mesh == nullptr || entry.mesh->shapeType() != vn::models::ShapeType::TriangleMesh) {
            continue;
        }
        ++face_entries;
        const vn::models::TriangleMesh& mesh = triangleMeshOf(entry);
        float                           xmin = std::numeric_limits<float>::infinity();
        float                           xmax = -std::numeric_limits<float>::infinity();
        for (const vn::math::Vec3f& position : mesh.positions()) {
            xmin = std::min(xmin, position.x);
            xmax = std::max(xmax, position.x);
        }
        if (xmax < 0.0f) {
            ++left_chunks;
        }
        if (xmin > 0.0f) {
            ++right_chunks;
        }
    }
    EXPECT_GT(face_entries, 2u) << "the fixture must span more than one face chunk";
    EXPECT_GT(left_chunks, 0u) << "a chunk entirely inside the left cluster proves spatial grouping";
    EXPECT_GT(right_chunks, 0u) << "a chunk entirely inside the right cluster proves spatial grouping";
}

#endif // defined(VN_BREP_TEST_HAS_OCCT)
