#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/ModelSubset.hpp>
#include <vine/models/TriangleMesh.hpp>

namespace
{

using vn::models::ColorMaterial;
using vn::models::Model;
using vn::models::ModelSubset;
using vn::models::TriangleMesh;
using vn::models::Vec3fArray;
using vn::models::UInt32Array;

vn::sptr<TriangleMesh> makeTriangleMesh(const std::vector<float>& positions, const std::vector<std::uint32_t>& indices)
{
    Vec3fArray points;
    for (std::size_t index = 0u; index + 2u < positions.size(); index += 3u) {
        points.emplace_back(positions[index], positions[index + 1u], positions[index + 2u]);
    }
    auto mesh = vn::make_shared<TriangleMesh>();
    mesh->setPositions(std::move(points));
    mesh->setIndices(UInt32Array(indices.begin(), indices.end()));
    mesh->setName(vn::String::fromUtf8("mesh"));
    return mesh;
}

Model makeSharedEntryModel(vn::sptr<TriangleMesh>& shared_mesh, vn::sptr<ColorMaterial>& material)
{
    shared_mesh = makeTriangleMesh({ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
                                     0.0f, 0.0f, 1.0f },
                                   { 0u, 1u, 2u, 0u, 1u, 3u });
    material = vn::make_shared<ColorMaterial>();
    material->setName(vn::String::fromUtf8("paint"));

    Model model;
    Model::Entry entry;
    entry.mesh     = shared_mesh;
    entry.material = material;

    Model::Node root;
    root.name = vn::String::fromUtf8("root");
    Model::Node left;
    left.name = vn::String::fromUtf8("left");
    left.transform.element(0, 3) = -2.0;
    left.meshes                  = { 0u };
    Model::Node right;
    right.name = vn::String::fromUtf8("right");
    right.transform.element(0, 3) = 2.0;
    right.meshes                  = { 0u };
    root.children                 = { 1u, 2u };

    model.setRoot(0u);
    model.setNodes({ root, left, right });
    model.setMeshes({ entry });
    return model;
}

} // namespace

TEST(ModelSubsetTest, AllKeepsHierarchyTransformsAndSharedEntries)
{
    vn::sptr<TriangleMesh>   mesh;
    vn::sptr<ColorMaterial>  material;
    const Model              source = makeSharedEntryModel(mesh, material);

    ModelSubset subset(source);
    subset.includeAll();
    const std::optional<Model> built = subset.build();
    ASSERT_TRUE(built.has_value());
    ASSERT_EQ(built->nodes().size(), 3u);
    EXPECT_EQ(built->root(), 0u);
    EXPECT_EQ(built->nodes()[0].name.as_std_str(), std::string("root"));
    EXPECT_EQ(built->nodes()[1].name.as_std_str(), std::string("left"));
    EXPECT_DOUBLE_EQ(built->nodes()[1].transform.element(0, 3), -2.0);
    EXPECT_EQ(built->nodes()[2].name.as_std_str(), std::string("right"));
    EXPECT_DOUBLE_EQ(built->nodes()[2].transform.element(0, 3), 2.0);
    ASSERT_EQ(built->meshes().size(), 1u);
    EXPECT_EQ(built->meshes()[0].mesh.get(), mesh.get()) << "an unfiltered entry shares the source mesh";
    EXPECT_EQ(built->meshes()[0].material.get(), material.get());
    EXPECT_EQ(built->nodes()[1].meshes, (std::vector<std::uint32_t>{ 0u }));
    EXPECT_EQ(built->nodes()[2].meshes, (std::vector<std::uint32_t>{ 0u }));
}

TEST(ModelSubsetTest, NodeSubsetKeepsAncestorsAndDropsUnrelatedBranches)
{
    vn::sptr<TriangleMesh>  mesh;
    vn::sptr<ColorMaterial> material;
    const Model             source = makeSharedEntryModel(mesh, material);

    ModelSubset subset(source);
    subset.includeNode(2u);
    subset.includeAllEntries();
    const std::optional<Model> built = subset.build();
    ASSERT_TRUE(built.has_value());
    ASSERT_EQ(built->nodes().size(), 2u) << "root is kept as the ancestor of the selected child";
    EXPECT_EQ(built->nodes()[0].name.as_std_str(), std::string("root"));
    EXPECT_EQ(built->nodes()[1].name.as_std_str(), std::string("right"));
    EXPECT_DOUBLE_EQ(built->nodes()[1].transform.element(0, 3), 2.0);
    EXPECT_EQ(built->nodes()[0].children, (std::vector<std::uint32_t>{ 1u }));
    EXPECT_EQ(built->nodes()[1].meshes, (std::vector<std::uint32_t>{ 0u }));
}

TEST(ModelSubsetTest, TriangleSubsetCompactsVerticesAndKeepsChannels)
{
    auto mesh = makeTriangleMesh({ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
                                   0.0f, 0.0f, 1.0f },
                                 { 0u, 1u, 2u, 0u, 1u, 3u });
    mesh->setNormals(Vec3fArray{ { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 1.0f },
                                 { 0.0f, 1.0f, 0.0f } });
    mesh->setColors(vn::models::Vec4fArray{ { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f, 1.0f },
                                            { 0.0f, 0.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } });

    Model model;
    Model::Entry entry;
    entry.mesh = mesh;
    Model::Node root;
    root.meshes = { 0u };
    model.setRoot(0u);
    model.setNodes({ root });
    model.setMeshes({ entry });

    ModelSubset subset(model);
    subset.includeAllNodes();
    subset.includeTriangle(0u, 1u);
    const std::optional<Model> built = subset.build();
    ASSERT_TRUE(built.has_value());
    ASSERT_EQ(built->meshes().size(), 1u);
    const auto& derived = *built->meshes()[0].mesh;
    EXPECT_EQ(derived.triangleCount(), 1u);
    EXPECT_EQ(derived.vertexCount(), 3u);
    EXPECT_EQ(derived.name().as_std_str(), std::string("mesh"));
    ASSERT_EQ(derived.normals().size(), 3u);
    ASSERT_EQ(derived.colors().size(), 3u);
    const auto corners = derived.triangleAt(0u);
    ASSERT_TRUE(corners.has_value());
    EXPECT_EQ(*corners, (std::array<std::uint32_t, 3>{ 0u, 1u, 2u }));
    EXPECT_FLOAT_EQ(derived.positions()[2].z, 1.0f) << "the selected triangle's third vertex is compacted in";
    EXPECT_FLOAT_EQ(derived.normals()[2].y, 1.0f);
    EXPECT_FLOAT_EQ(derived.colors()[2].x, 1.0f);
}

TEST(ModelSubsetTest, PerNodeTriangleFiltersCreateDistinctEntriesForSharedSourceEntry)
{
    vn::sptr<TriangleMesh>  mesh;
    vn::sptr<ColorMaterial> material;
    const Model             source = makeSharedEntryModel(mesh, material);

    ModelSubset subset(source);
    subset.includeNodeTriangle(1u, 0u, 0u);
    subset.includeNodeTriangle(2u, 0u, 1u);
    const std::optional<Model> built = subset.build();
    ASSERT_TRUE(built.has_value());
    ASSERT_EQ(built->nodes().size(), 3u);
    ASSERT_EQ(built->meshes().size(), 2u) << "different per-node triangle sets cannot share one derived entry";
    const std::uint32_t left_entry  = built->nodes()[1].meshes.front();
    const std::uint32_t right_entry = built->nodes()[2].meshes.front();
    EXPECT_NE(left_entry, right_entry);
    EXPECT_EQ(built->meshes()[left_entry].mesh->triangleCount(), 1u);
    EXPECT_EQ(built->meshes()[right_entry].mesh->triangleCount(), 1u);
    EXPECT_EQ(built->meshes()[left_entry].material.get(), material.get());
    EXPECT_EQ(built->meshes()[right_entry].material.get(), material.get());
}

TEST(ModelSubsetTest, GlobalTriangleFilterAppliesToEveryNodeReferencingTheEntry)
{
    vn::sptr<TriangleMesh>  mesh;
    vn::sptr<ColorMaterial> material;
    const Model             source = makeSharedEntryModel(mesh, material);

    ModelSubset subset(source);
    subset.includeAllNodes();
    subset.includeTriangle(0u, 0u);
    const std::optional<Model> built = subset.build();
    ASSERT_TRUE(built.has_value());
    ASSERT_EQ(built->meshes().size(), 1u);
    EXPECT_EQ(built->meshes()[0].mesh->triangleCount(), 1u);
    EXPECT_EQ(built->nodes()[1].meshes, built->nodes()[2].meshes)
      << "identical global filters keep the derived entry shared";
}

TEST(ModelSubsetTest, MalformedOrEmptySubsetsReturnNoModel)
{
    vn::sptr<TriangleMesh>  mesh;
    vn::sptr<ColorMaterial> material;
    const Model             source = makeSharedEntryModel(mesh, material);

    ModelSubset empty(source);
    EXPECT_FALSE(empty.build().has_value()) << "a plan that includes nothing produces no model";

    Model malformed = source;
    malformed.setRoot(99u);
    ModelSubset bad_root(malformed);
    bad_root.includeAll();
    EXPECT_FALSE(bad_root.build().has_value());

    Model bad_child = source;
    std::vector<Model::Node> nodes = bad_child.nodes();
    nodes[0].children.push_back(99u);
    bad_child.setNodes(std::move(nodes));
    ModelSubset bad_child_subset(bad_child);
    bad_child_subset.includeAll();
    EXPECT_FALSE(bad_child_subset.build().has_value());

    Model bad_mesh = source;
    std::vector<Model::Entry> entries = bad_mesh.meshes();
    entries[0].mesh.reset();
    bad_mesh.setMeshes(std::move(entries));
    ModelSubset bad_mesh_subset(bad_mesh);
    bad_mesh_subset.includeAll();
    EXPECT_FALSE(bad_mesh_subset.build().has_value());
}
