#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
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

TEST(MeshVisibilityTest, UnselectedNodesToHideKeepsSelectedSubtreesAndTheirAncestors)
{
    const auto        model = makeTreeModel();
    const MeshVisibility visibility;

    const std::uint32_t branch = 1u;
    const std::uint32_t leaf_b = 3u;
    const std::uint32_t root   = 0u;

    // Selecting a leaf keeps the ancestor path visible and hides the sibling branch.
    const std::vector<std::uint32_t> leaf_plan =
      visibility.unselectedNodesToHide(*model, std::span<const std::uint32_t>(&leaf_b, 1u));
    EXPECT_EQ(leaf_plan, (std::vector<std::uint32_t>{ 2u }));

    // A selected node keeps its whole subtree (the unit hide_selected addresses), so selecting the branch hides
    // only the other child of the root.
    const std::vector<std::uint32_t> branch_plan =
      visibility.unselectedNodesToHide(*model, std::span<const std::uint32_t>(&branch, 1u));
    EXPECT_EQ(branch_plan, (std::vector<std::uint32_t>{ 2u }));

    // Selecting the root keeps the whole model visible: nothing needs hiding.
    EXPECT_TRUE(visibility.unselectedNodesToHide(*model, std::span<const std::uint32_t>(&root, 1u)).empty());

    // No selection, an invalid index and a malformed root all produce an empty plan.
    EXPECT_TRUE(visibility.unselectedNodesToHide(*model, {}).empty());
    const std::uint32_t invalid = 99u;
    EXPECT_TRUE(visibility.unselectedNodesToHide(*model, std::span<const std::uint32_t>(&invalid, 1u)).empty());
    vn::models::Model malformed = *model;
    malformed.setRoot(99u);
    EXPECT_TRUE(visibility.unselectedNodesToHide(malformed, std::span<const std::uint32_t>(&branch, 1u)).empty());

    // Applying the plan leaves the leaf and its ancestors visible.
    MeshVisibility isolated;
    for (const std::uint32_t index : leaf_plan) {
        isolated.setVisible(index, false);
    }
    EXPECT_EQ(visibleList(isolated, *model), (std::vector<std::uint32_t>{ 0u, 1u, 3u }));
}

TEST(MeshVisibilityTest, UnselectedNodesToHideIsCycleSafe)
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node first;
    first.children = { 1u };
    vn::models::Model::Node second;
    second.children = { 0u };
    model->setNodes({ first, second });
    model->setRoot(0u);

    const MeshVisibility visibility;
    const std::uint32_t  node = 1u;
    EXPECT_TRUE(visibility.unselectedNodesToHide(*model, std::span<const std::uint32_t>(&node, 1u)).empty());
}

TEST(MeshVisibilityTest, UnselectedNodesToHideKeepsEverySelectedSubtreeAndAncestorOnSharedAndCyclicModels)
{
    const auto check_keeps = [](const vn::models::Model& model, const std::vector<std::uint32_t>& selected) {
        const MeshVisibility visibility;
        const std::vector<std::uint32_t> plan = visibility.unselectedNodesToHide(
          model, std::span<const std::uint32_t>(selected.data(), selected.size()));

        MeshVisibility applied;
        for (const std::uint32_t index : plan) {
            applied.setVisible(index, false);
        }
        const std::vector<std::uint32_t> visible = applied.visibleNodes(model);
        const auto is_visible = [&visible](const std::uint32_t index) {
            return std::find(visible.begin(), visible.end(), index) != visible.end();
        };

        // Every selected node and every descendant of it stays visible.
        std::vector<bool> seen(model.nodes().size(), false);
        std::vector<std::uint32_t> work = selected;
        for (const std::uint32_t index : selected) {
            seen[index] = true;
        }
        while (!work.empty()) {
            const std::uint32_t index = work.back();
            work.pop_back();
            EXPECT_TRUE(is_visible(index)) << "selected/descendant node " << index << " must stay visible";
            for (const std::uint32_t child : model.nodes()[index].children) {
                if (child < model.nodes().size() && !seen[child]) {
                    seen[child] = true;
                    work.push_back(child);
                }
            }
        }

        // Every ancestor of a selected node that is reachable from the root stays visible.
        std::vector<std::vector<std::uint32_t>> parents(model.nodes().size());
        for (std::size_t index = 0; index < model.nodes().size(); ++index) {
            for (const std::uint32_t child : model.nodes()[index].children) {
                if (child < model.nodes().size()) {
                    parents[child].push_back(static_cast<std::uint32_t>(index));
                }
            }
        }
        std::vector<bool> reachable(model.nodes().size(), false);
        if (model.root() < model.nodes().size()) {
            std::vector<std::uint32_t> walk{ model.root() };
            reachable[model.root()] = true;
            while (!walk.empty()) {
                const std::uint32_t index = walk.back();
                walk.pop_back();
                for (const std::uint32_t child : model.nodes()[index].children) {
                    if (child < model.nodes().size() && !reachable[child]) {
                        reachable[child] = true;
                        walk.push_back(child);
                    }
                }
            }
        }
        std::fill(seen.begin(), seen.end(), false);
        work = selected;
        for (const std::uint32_t index : selected) {
            seen[index] = true;
        }
        while (!work.empty()) {
            const std::uint32_t index = work.back();
            work.pop_back();
            if (reachable[index]) {
                EXPECT_TRUE(is_visible(index)) << "ancestor node " << index << " must stay visible";
            }
            for (const std::uint32_t parent : parents[index]) {
                if (!seen[parent]) {
                    seen[parent] = true;
                    work.push_back(parent);
                }
            }
        }
    };

    // The two counterexamples: a selected node's child reachable only through a second path, and a cycle that makes
    // a branch both an ancestor path and a rejected memoized branch.
    {
        auto model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node n0;
        n0.children = { 1u, 2u };
        vn::models::Model::Node n1;
        n1.children = { 3u };
        vn::models::Model::Node n2;
        vn::models::Model::Node n3;
        n3.children = { 2u };
        model->setNodes({ n0, n1, n2, n3 });
        model->setRoot(0u);
        check_keeps(*model, { 3u });
        EXPECT_TRUE(MeshVisibility{}.unselectedNodesToHide(*model, std::span<const std::uint32_t>(std::array{ 3u }.data(), 1u)).empty());
    }
    {
        auto model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node n0;
        n0.children = { 1u, 2u };
        vn::models::Model::Node n1;
        n1.children = { 0u, 2u, 3u };
        vn::models::Model::Node n2;
        n2.children = { 1u };
        vn::models::Model::Node n3;
        n3.children = { 0u };
        model->setNodes({ n0, n1, n2, n3 });
        model->setRoot(0u);
        check_keeps(*model, { 3u });
        EXPECT_TRUE(MeshVisibility{}.unselectedNodesToHide(*model, std::span<const std::uint32_t>(std::array{ 3u }.data(), 1u)).empty());
    }
    // A shared descendant plus an unneeded sibling branch: the plan hides the sibling, not the shared subtree.
    {
        auto model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node n0;
        n0.children = { 1u, 2u };
        vn::models::Model::Node n1;
        n1.children = { 3u };
        vn::models::Model::Node n2;
        n2.children = { 4u };
        vn::models::Model::Node n3;
        n3.children = { 4u };
        vn::models::Model::Node n4;
        model->setNodes({ n0, n1, n2, n3, n4 });
        model->setRoot(0u);
        const std::uint32_t selected = 3u;
        const std::vector<std::uint32_t> plan =
          MeshVisibility{}.unselectedNodesToHide(*model, std::span<const std::uint32_t>(&selected, 1u));
        EXPECT_EQ(plan, (std::vector<std::uint32_t>{ 2u }));
        check_keeps(*model, { 3u });
    }
    // A cyclic model with an unneeded sibling branch.
    {
        auto model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node n0;
        n0.children = { 1u, 2u };
        vn::models::Model::Node n1;
        n1.children = { 0u, 3u };
        vn::models::Model::Node n2;
        vn::models::Model::Node n3;
        model->setNodes({ n0, n1, n2, n3 });
        model->setRoot(0u);
        const std::uint32_t selected = 3u;
        const std::vector<std::uint32_t> plan =
          MeshVisibility{}.unselectedNodesToHide(*model, std::span<const std::uint32_t>(&selected, 1u));
        EXPECT_EQ(plan, (std::vector<std::uint32_t>{ 2u }));
        check_keeps(*model, { 3u });
    }
}
