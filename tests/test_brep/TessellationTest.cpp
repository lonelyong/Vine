#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

#include <vine/String.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

using vn::brep::hasBackend;
using vn::brep::tessellateToMesh;
using vn::brep::tessellateToModel;

namespace
{

/// How far a normal's length may sit from 1.
constexpr float kUnitNormalTolerance = 1.0e-4f;

/// One face's mesh as a triangle mesh, which is what tessellateToModel() puts in every face node's entry.
const vn::models::TriangleMesh& triangleMeshOf(const vn::models::Model::Entry& entry)
{
    return vn::obj_cast<vn::models::TriangleMesh>(*entry.mesh);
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

TEST(Tessellation, aBuildWithoutABackendProducesNoModel)
{
    if (hasBackend()) {
        GTEST_SKIP() << "this build has the backend";
    }

    // The module carries the contract without a backend: the capability query says so, and a call produces nothing.
    const vn::models::BrepShape shape;

    EXPECT_FALSE(tessellateToModel(shape));
}

TEST(Tessellation, aSolidWithoutAShapeProducesNoModel)
{
    // Holds in every build: an empty BrepShape has nothing to tessellate, backend or not.
    const vn::models::BrepShape shape;

    EXPECT_FALSE(tessellateToModel(shape));
}

TEST(Tessellation, aBoxBecomesOneNodeAndOneMeshEntryPerFace)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    vn::models::Box box(2.0f, 4.0f, 6.0f);
    box.setName(vn::String::fromUtf8("part"));
    const auto solid = vn::brep::makeBrep(box);
    ASSERT_NE(solid.get(), nullptr);

    const auto model = tessellateToModel(*solid);
    ASSERT_TRUE(model);

    // One root node names the solid and draws nothing itself; each of the six faces is a node of its own that
    // draws one mesh entry.
    ASSERT_EQ(model->root(), 0u);
    ASSERT_EQ(model->nodes().size(), 7u);
    const vn::models::Model::Node& root = model->nodes()[0];
    EXPECT_EQ(root.name.as_std_str(), std::string("part"));
    EXPECT_TRUE(root.transform.isIdentity());
    EXPECT_TRUE(root.meshes.empty());
    ASSERT_EQ(root.children.size(), 6u);
    ASSERT_EQ(model->meshes().size(), 6u);

    std::size_t total_triangles = 0u;
    for (std::size_t face_index = 0u; face_index < root.children.size(); ++face_index) {
        const std::uint32_t node_index = root.children[face_index];
        ASSERT_LT(node_index, model->nodes().size());
        const vn::models::Model::Node& face_node = model->nodes()[node_index];
        EXPECT_TRUE(face_node.children.empty());
        ASSERT_EQ(face_node.meshes.size(), 1u);
        EXPECT_EQ(face_node.meshes[0], face_index);

        const vn::models::Model::Entry& entry = model->meshes()[face_node.meshes[0]];
        EXPECT_EQ(entry.material, nullptr);
        ASSERT_TRUE(entry.mesh);

        const vn::models::TriangleMesh& face = triangleMeshOf(entry);
        EXPECT_EQ(face.triangleCount(), 2u);
        EXPECT_EQ(face.vertexCount(), 4u);
        ASSERT_EQ(face.normals().size(), face.vertexCount());
        for (const auto& normal : face.normals()) {
            EXPECT_NEAR(std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z), 1.0f, kUnitNormalTolerance);
        }
        for (const std::uint32_t index : face.indices()) {
            EXPECT_LT(index, face.vertexCount());
        }
        total_triangles += face.triangleCount();
    }

    // A box is six flat faces of two triangles each: the per-face entries sum to twelve triangles, and the
    // default options produce the unit normals of every face.
    EXPECT_EQ(total_triangles, 12u);
}

TEST(Tessellation, theOptionsReachEveryFace)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_TRUE(solid);

    const vn::brep::TessellationOptions options{ 0.1, 0.5, false };
    const auto                          model = tessellateToModel(*solid, options);
    ASSERT_TRUE(model);
    ASSERT_EQ(model->meshes().size(), 6u);

    for (const vn::models::Model::Entry& entry : model->meshes()) {
        ASSERT_TRUE(entry.mesh);
        const vn::models::TriangleMesh& face = triangleMeshOf(entry);
        EXPECT_TRUE(face.normals().empty());
    }
}

TEST(Tessellation, withoutFacesNothingIsProduced)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_TRUE(solid);

    vn::brep::TessellationOptions options;
    options.faces = false;

    EXPECT_FALSE(tessellateToModel(*solid, options)) << "faces are the only geometry the tessellation converts today";
    EXPECT_FALSE(tessellateToMesh(*solid, options));
}

TEST(Tessellation, anEdgeRequestProducesNoEntryYet)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_TRUE(solid);

    vn::brep::TessellationOptions options;
    options.edges = true;

    // The option is the mechanism for edges; models has no curve geometry yet, so a box with edges requested is
    // still the six face nodes alone.
    const auto model = tessellateToModel(*solid, options);
    ASSERT_TRUE(model);
    EXPECT_EQ(model->nodes().size(), 7u);
    EXPECT_EQ(model->meshes().size(), 6u);

    const auto mesh = tessellateToMesh(*solid, options);
    ASSERT_TRUE(mesh);
    EXPECT_EQ(mesh->triangleCount(), 12u);
}

TEST(Tessellation, aCurvedFaceKeepsItsBlockAndOrderAcrossRuns)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    // A cylinder has one curved side and two caps: the faces differ in triangle count, and the extraction runs one
    // task per face. A block that landed in another face's slot - or an order that followed task completion instead
    // of face order - would show as a different mesh between the reference run and a repeated run.
    const auto solid = vn::brep::makeBrep(vn::models::Cylinder(2.0f, 5.0f));
    ASSERT_TRUE(solid);

    const auto reference = tessellateToModel(*solid);
    ASSERT_TRUE(reference);
    ASSERT_EQ(reference->meshes().size(), 3u);

    for (int run = 0; run < 8; ++run) {
        const auto model = tessellateToModel(*solid);
        ASSERT_TRUE(model);
        ASSERT_EQ(model->meshes().size(), reference->meshes().size());

        for (std::size_t index = 0u; index < model->meshes().size(); ++index) {
            const vn::models::TriangleMesh& face     = triangleMeshOf(model->meshes()[index]);
            const vn::models::TriangleMesh& expected = triangleMeshOf(reference->meshes()[index]);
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
    }
}
