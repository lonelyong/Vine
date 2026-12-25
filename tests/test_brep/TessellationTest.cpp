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
#include <vine/models/Model.hpp>

using vn::brep::hasBackend;
using vn::brep::modelFromBrep;
using vn::brep::tessellate;

namespace
{

/// How far a normal's length may sit from 1.
constexpr float kUnitNormalTolerance = 1.0e-4f;

/// One face's mesh as a triangle mesh, which is what modelFromBrep() puts in every entry.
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

    // The module carries the contract without a backend: the capability query says so, and a call produces nothing.
    const vn::models::BrepShape shape;

    EXPECT_FALSE(tessellate(shape));
}

TEST(Tessellation, aSolidWithoutAShapeProducesNoMesh)
{
    // Holds in every build: an empty BrepShape has nothing to triangulate, backend or not.
    const vn::models::BrepShape shape;

    EXPECT_FALSE(tessellate(shape));
}

TEST(Tessellation, aBoxTessellatesIntoTwelveTrianglesWithUnitNormals)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_NE(solid.get(), nullptr);

    const auto mesh = tessellate(*solid);
    ASSERT_NE(mesh.get(), nullptr);

    // A box is six flat faces, two triangles each, and the per-face vertices stay unwelded (six faces of four
    // corners). The normals are produced because the default options ask for them.
    EXPECT_EQ(mesh->triangleCount(), 12u);
    EXPECT_EQ(mesh->vertexCount(), 24u);
    ASSERT_EQ(mesh->normals().size(), mesh->vertexCount());

    for (const auto& normal : mesh->normals()) {
        EXPECT_NEAR(std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z), 1.0f, 1.0e-4f);
    }
}

TEST(ModelFromBrep, aBuildWithoutABackendProducesNoModel)
{
    if (hasBackend()) {
        GTEST_SKIP() << "this build has the backend";
    }

    // Without the backend the entry exists and answers null, the same contract tessellate() carries.
    const vn::models::BrepShape shape;
    EXPECT_FALSE(modelFromBrep(shape));
}

TEST(ModelFromBrep, aSolidWithoutAShapeProducesNoModel)
{
    // Holds in every build: an empty BrepShape describes no face.
    const vn::models::BrepShape shape;
    EXPECT_FALSE(modelFromBrep(shape));
}

TEST(ModelFromBrep, aBoxBecomesOneFaceEntryPerFace)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    vn::models::Box box(2.0f, 4.0f, 6.0f);
    box.setName(vn::String::fromUtf8("part"));
    const auto solid = vn::brep::makeBrep(box);
    ASSERT_TRUE(solid);

    const auto model = modelFromBrep(*solid);
    ASSERT_TRUE(model);

    // One root node names the solid and draws every face entry, one per B-rep face.
    ASSERT_EQ(model->root(), 0u);
    ASSERT_EQ(model->nodes().size(), 1u);
    const vn::models::Model::Node& root = model->nodes()[0];
    EXPECT_EQ(root.name.as_std_str(), std::string("part"));
    EXPECT_TRUE(root.transform.isIdentity());
    EXPECT_TRUE(root.children.empty());
    EXPECT_EQ(root.meshes.size(), 6u);
    ASSERT_EQ(model->meshes().size(), 6u);

    std::size_t total_triangles = 0u;
    for (std::size_t entry_index = 0u; entry_index < root.meshes.size(); ++entry_index) {
        EXPECT_EQ(root.meshes[entry_index], entry_index);
        const vn::models::Model::Entry& entry = model->meshes()[entry_index];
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

    // A box is six flat faces of two triangles: the per-face entries sum to the same twelve triangles
    // tessellate() produces in its single mesh.
    EXPECT_EQ(total_triangles, 12u);
}

TEST(ModelFromBrep, theOptionsReachEveryFace)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_TRUE(solid);

    const vn::brep::TessellationOptions options{ 0.1, 0.5, false };
    const auto                          model = modelFromBrep(*solid, options);
    ASSERT_TRUE(model);
    ASSERT_EQ(model->meshes().size(), 6u);

    for (const vn::models::Model::Entry& entry : model->meshes()) {
        ASSERT_TRUE(entry.mesh);
        const vn::models::TriangleMesh& face = triangleMeshOf(entry);
        EXPECT_TRUE(face.normals().empty());
    }
}
