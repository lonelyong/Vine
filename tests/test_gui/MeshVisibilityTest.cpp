#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/models/Model.hpp>

#include "MeshVisibility.hpp"

namespace
{

using namespace meshstudio;

vn::sptr<vn::models::Model> makeTreeModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1u, 2u };
    vn::models::Model::Node branch;
    branch.name     = u8"branch";
    branch.children = { 3u };
    vn::models::Model::Node leaf_a;
    leaf_a.name = u8"leaf_a";
    vn::models::Model::Node leaf_b;
    leaf_b.name = u8"leaf_b";
    model->setNodes({ root, branch, leaf_a, leaf_b });
    model->setRoot(0u);
    return model;
}

std::vector<std::uint32_t> visibleList(const MeshVisibility& visibility, const vn::models::Model& model)
{
    return visibility.visibleNodes(model);
}

} // namespace

TEST(MeshVisibilityTest, HiddenNodesExcludeTheirWholeSubtreeUntilShowAll)
{
    const auto     model = makeTreeModel();
    MeshVisibility visibility;
    EXPECT_FALSE(visibility.hasHidden());
    EXPECT_EQ(visibleList(visibility, *model), (std::vector<std::uint32_t>{ 0u, 1u, 3u, 2u }));

    visibility.setVisible(1u, false);
    EXPECT_TRUE(visibility.hasHidden());
    EXPECT_FALSE(visibility.isVisible(1u));
    EXPECT_TRUE(visibility.isVisible(3u)) << "the child's own flag stays visible; its ancestor hides it";
    EXPECT_EQ(visibleList(visibility, *model), (std::vector<std::uint32_t>{ 0u, 2u }));

    visibility.setVisible(2u, false);
    EXPECT_EQ(visibleList(visibility, *model), (std::vector<std::uint32_t>{ 0u }));

    EXPECT_TRUE(visibility.showAll());
    EXPECT_FALSE(visibility.hasHidden());
    EXPECT_EQ(visibleList(visibility, *model), (std::vector<std::uint32_t>{ 0u, 1u, 3u, 2u }));
    EXPECT_FALSE(visibility.showAll()) << "nothing hidden is a no-op";
}

TEST(MeshVisibilityTest, ANodeReferencedByTwoParentsIsListedOnce)
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u, 2u };
    vn::models::Model::Node first;
    first.children = { 3u };
    vn::models::Model::Node second;
    second.children = { 3u };
    vn::models::Model::Node shared;
    model->setNodes({ root, first, second, shared });
    model->setRoot(0u);

    MeshVisibility visibility;
    EXPECT_EQ(visibleList(visibility, *model), (std::vector<std::uint32_t>{ 0u, 1u, 3u, 2u }));

    visibility.setVisible(1u, false);
    EXPECT_EQ(visibleList(visibility, *model), (std::vector<std::uint32_t>{ 0u, 2u, 3u }))
      << "the shared node is still visible through the other parent";
}

TEST(MeshVisibilityTest, AnEmptyOrMalformedModelHasNoVisibleNodes)
{
    MeshVisibility visibility;
    vn::models::Model empty;
    EXPECT_TRUE(visibility.visibleNodes(empty).empty());

    auto model = makeTreeModel();
    model->setRoot(99u);
    EXPECT_TRUE(visibility.visibleNodes(*model).empty());
}
