#include <gtest/gtest.h>

#include <cstddef>
#include <memory>

#include <vine/String.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <robotstudio/kit/DeviceKinds.hpp>

#include "SceneSelection.hpp"

namespace
{

using namespace robotstudio;

} // namespace

TEST(SceneSelectionTest, ObjectAndLinkDomainsAreExclusiveAndApplyModes)
{
    SceneSelection selection;
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Object);
    EXPECT_TRUE(selection.empty());

    vn::robotics::workcell::RigidObject first(vn::String(u8"first"));
    vn::robotics::workcell::RigidObject second(vn::String(u8"second"));
    const auto* kind = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    ASSERT_NE(nullptr, kind);
    std::unique_ptr<vn::robotics::workcell::Device> device = kind->create(vn::String(u8"robot"));
    ASSERT_NE(nullptr, device.get());

    const SelectionChange first_selected = selection.selectObject(&first);
    EXPECT_TRUE(hasObjectSelectionChange(first_selected));
    EXPECT_FALSE(first_selected.activeDomainChanged());
    EXPECT_EQ(selection.objectCount(), 1u);
    EXPECT_TRUE(selection.containsObject(&first));
    EXPECT_FALSE(selection.selectObject(&first).any()) << "replacing one object with itself is a no-op";

    const SelectionChange second_added = selection.selectObject(&second, SelectionMode::Add);
    EXPECT_TRUE(hasObjectSelectionChange(second_added));
    EXPECT_FALSE(second_added.activeDomainChanged());
    EXPECT_EQ(selection.objectCount(), 2u);
    EXPECT_TRUE(selection.containsObject(&first));
    EXPECT_TRUE(selection.containsObject(&second));

    const SelectionChange first_removed = selection.selectObject(&first, SelectionMode::Remove);
    EXPECT_TRUE(hasObjectSelectionChange(first_removed));
    EXPECT_FALSE(first_removed.activeDomainChanged());
    EXPECT_FALSE(selection.containsObject(&first));
    EXPECT_TRUE(selection.containsObject(&second));

    const SelectionChange link_selected = selection.selectLink(LinkAddress{ device.get(), 1u });
    EXPECT_TRUE(hasLinkSelectionChange(link_selected));
    EXPECT_TRUE(hasObjectSelectionChange(link_selected)) << "selecting a link clears the whole-object group";
    EXPECT_TRUE(link_selected.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Link);
    EXPECT_TRUE(selection.selectedObjects().empty());
    EXPECT_EQ(selection.linkCount(), 1u);
    EXPECT_TRUE(selection.containsLink(LinkAddress{ device.get(), 1u }));

    // Remove is a pure deletion: it never switches the active domain or clears the other group.
    const SelectionChange absent_removed = selection.selectLink(LinkAddress{ device.get(), 4u }, SelectionMode::Remove);
    EXPECT_FALSE(absent_removed.any());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Link);
    EXPECT_EQ(selection.linkCount(), 1u);

    const SelectionChange link_removed = selection.selectLink(LinkAddress{ device.get(), 1u }, SelectionMode::Remove);
    EXPECT_TRUE(hasLinkSelectionChange(link_removed));
    EXPECT_FALSE(link_removed.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Link);
    EXPECT_TRUE(selection.empty());

    // Switching the active domain clears the other group and keeps the target group.
    selection.selectLink(LinkAddress{ device.get(), 0u });
    const SelectionChange to_object = selection.setActiveDomain(SelectionDomain::Object);
    EXPECT_TRUE(to_object.activeDomainChanged());
    EXPECT_TRUE(hasLinkSelectionChange(to_object));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Object);
    EXPECT_TRUE(selection.empty());

    selection.selectObject(&first);
    const SelectionChange cleared = selection.clearAll();
    EXPECT_TRUE(hasObjectSelectionChange(cleared));
    EXPECT_FALSE(cleared.activeDomainChanged());
    EXPECT_TRUE(selection.empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Object);
}

TEST(SceneSelectionTest, PruneDropsOnlyKeysTheRebuildNoLongerHolds)
{
    SceneSelection selection;
    vn::robotics::workcell::RigidObject kept(vn::String(u8"kept"));
    vn::robotics::workcell::RigidObject gone(vn::String(u8"gone"));
    const auto* kind = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    ASSERT_NE(nullptr, kind);
    std::unique_ptr<vn::robotics::workcell::Device> device = kind->create(vn::String(u8"robot"));
    ASSERT_NE(nullptr, device.get());

    selection.selectObject(&kept);
    selection.selectObject(&gone, SelectionMode::Add);
    const SelectionChange object_pruned = selection.prune(
      [&kept](const ObjectKey object) { return object == &kept; },
      [](const LinkAddress&) { return true; });
    EXPECT_TRUE(hasObjectSelectionChange(object_pruned));
    EXPECT_FALSE(hasLinkSelectionChange(object_pruned));
    EXPECT_EQ(selection.objectCount(), 1u);
    EXPECT_TRUE(selection.containsObject(&kept));
    EXPECT_FALSE(selection.containsObject(&gone));
    EXPECT_FALSE(
      selection.prune([](const ObjectKey) { return true; }, [](const LinkAddress&) { return true; }).any());

    selection.selectLink(LinkAddress{ device.get(), 2u });
    const SelectionChange link_pruned = selection.prune(
      [](const ObjectKey) { return true; },
      [](const LinkAddress& link) { return link.index == 2u; });
    EXPECT_FALSE(link_pruned.any());

    const SelectionChange stale_pruned = selection.prune(
      [](const ObjectKey) { return true; },
      [](const LinkAddress&) { return false; });
    EXPECT_TRUE(hasLinkSelectionChange(stale_pruned));
    EXPECT_TRUE(selection.empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Link) << "an emptied selection keeps its active domain";
}
