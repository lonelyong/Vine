#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <vine/appfw/Selection.hpp>
#include <vine/windowing/InputEvent.hpp>

namespace
{

using vn::appfw::OrdinalSelectionSet;
using vn::appfw::SelectionChange;
using vn::appfw::SelectionDomainLayout;
using vn::appfw::SelectionDomainState;
using vn::appfw::SelectionMode;
using vn::appfw::SelectionSet;
using vn::appfw::selectionModeFor;
using vn::windowing::ModifierKey;

enum class TestDomain : std::uint8_t
{
    Occ       = 0,
    Vertex    = 1,
    Edge      = 2,
    Face      = 3,
    Shell     = 4,
};

enum class TestGroup : std::uint8_t
{
    Placement = 0,
    Element   = 1,
};

constexpr std::size_t kTestDomainCount = 5u;

std::vector<int> values(const SelectionSet<int>& set)
{
    return { set.values().begin(), set.values().end() };
}

constexpr SelectionDomainLayout<TestDomain, TestGroup, kTestDomainCount> kLayout{ std::array{
  TestGroup::Placement,
  TestGroup::Element,
  TestGroup::Element,
  TestGroup::Element,
  TestGroup::Element,
} };

} // namespace

TEST(SelectionTest, SelectionModeMapsTheStandardModifierChord)
{
    EXPECT_EQ(selectionModeFor(false, false), SelectionMode::Replace);
    EXPECT_EQ(selectionModeFor(false, true), SelectionMode::Add);
    EXPECT_EQ(selectionModeFor(true, false), SelectionMode::Toggle);
    EXPECT_EQ(selectionModeFor(true, true), SelectionMode::Remove);

    EXPECT_EQ(selectionModeFor(ModifierKey::None), SelectionMode::Replace);
    EXPECT_EQ(selectionModeFor(ModifierKey::Shift), SelectionMode::Add);
    EXPECT_EQ(selectionModeFor(ModifierKey::Control), SelectionMode::Toggle);
    EXPECT_EQ(selectionModeFor(ModifierKey::Control | ModifierKey::Shift), SelectionMode::Remove);
    EXPECT_EQ(selectionModeFor(ModifierKey::Alt), SelectionMode::Replace);
}

TEST(SelectionTest, SelectionSetAppliesEveryModeDeterministically)
{
    SelectionSet<int> set;
    EXPECT_TRUE(set.empty());

    EXPECT_TRUE(set.apply(SelectionMode::Replace, 7));
    EXPECT_EQ(values(set), (std::vector<int>{ 7 }));
    EXPECT_FALSE(set.apply(SelectionMode::Replace, 7)) << "replacing with the same single key is a no-op";

    EXPECT_TRUE(set.apply(SelectionMode::Add, 3));
    EXPECT_TRUE(set.apply(SelectionMode::Add, 9));
    EXPECT_FALSE(set.apply(SelectionMode::Add, 3));
    EXPECT_EQ(values(set), (std::vector<int>{ 3, 7, 9 }));
    EXPECT_TRUE(set.contains(7));

    EXPECT_TRUE(set.apply(SelectionMode::Remove, 7));
    EXPECT_FALSE(set.apply(SelectionMode::Remove, 7));
    EXPECT_EQ(values(set), (std::vector<int>{ 3, 9 }));

    EXPECT_TRUE(set.apply(SelectionMode::Toggle, 3));
    EXPECT_EQ(values(set), (std::vector<int>{ 9 }));
    EXPECT_TRUE(set.apply(SelectionMode::Toggle, 3));
    EXPECT_EQ(values(set), (std::vector<int>{ 3, 9 }));

    EXPECT_TRUE(set.apply(SelectionMode::Replace, 5));
    EXPECT_EQ(values(set), (std::vector<int>{ 5 }));

    EXPECT_TRUE(set.assign({ 8, 2, 8, 5 }));
    EXPECT_EQ(values(set), (std::vector<int>{ 2, 5, 8 }));
    EXPECT_TRUE(set.assign({ 4, 4, 1 }));
    EXPECT_EQ(values(set), (std::vector<int>{ 1, 4 }));
    EXPECT_TRUE(set.clear());
    EXPECT_TRUE(set.empty());
    EXPECT_FALSE(set.clear());
}

TEST(SelectionTest, OrdinalSelectionSetKeepsTailBitsClearAndAppliesModes)
{
    OrdinalSelectionSet set;
    set.resize(130u);
    EXPECT_EQ(set.size(), 130u);
    EXPECT_TRUE(set.empty());

    EXPECT_TRUE(set.apply(SelectionMode::Replace, 5u));
    EXPECT_TRUE(set.test(5u));
    EXPECT_FALSE(set.apply(SelectionMode::Replace, 5u));
    EXPECT_TRUE(set.apply(SelectionMode::Add, 129u));
    EXPECT_TRUE(set.apply(SelectionMode::Add, 64u));
    EXPECT_EQ(set.count(), 3u);
    EXPECT_FALSE(set.set(130u, true)) << "an ordinal past size is ignored";
    EXPECT_FALSE(set.test(130u));

    std::vector<std::size_t> visited;
    set.forEachSet([&](const std::size_t ordinal) { visited.push_back(ordinal); });
    EXPECT_EQ(visited, (std::vector<std::size_t>{ 5u, 64u, 129u }));

    EXPECT_TRUE(set.apply(SelectionMode::Toggle, 64u));
    EXPECT_FALSE(set.test(64u));
    EXPECT_TRUE(set.apply(SelectionMode::Remove, 5u));
    EXPECT_FALSE(set.test(5u));
    EXPECT_EQ(set.count(), 1u);
    EXPECT_TRUE(set.apply(SelectionMode::Replace, 3u));
    EXPECT_EQ(set.count(), 1u);
    EXPECT_TRUE(set.test(3u));

    set.setAll();
    EXPECT_EQ(set.count(), 130u) << "tail bits beyond size stay clear";
    EXPECT_TRUE(set.clear());
    EXPECT_TRUE(set.empty());
    EXPECT_FALSE(set.clear());
}

TEST(SelectionTest, DomainStateRetainsWithinOneGroupAndClearsOtherGroups)
{
    SelectionDomainState<TestDomain, TestGroup, kTestDomainCount> domains{ kLayout, TestDomain::Face };
    bool occ_selected = false;
    bool face_selected = true;
    bool edge_selected = false;

    const auto clear_domain = [&](const TestDomain domain) {
        if (domain == TestDomain::Occ && occ_selected) {
            occ_selected = false;
            return true;
        }
        if (domain == TestDomain::Face && face_selected) {
            face_selected = false;
            return true;
        }
        if (domain == TestDomain::Edge && edge_selected) {
            edge_selected = false;
            return true;
        }
        return false;
    };

    // Face -> Edge stays inside one group: both sets are retained and only the active domain moves.
    const SelectionChange<TestDomain, kTestDomainCount> to_edge = domains.activate(TestDomain::Edge, clear_domain);
    EXPECT_TRUE(to_edge.activeDomainChanged());
    EXPECT_FALSE(to_edge.anyDomainChanged());
    EXPECT_EQ(domains.activeDomain(), TestDomain::Edge);
    EXPECT_TRUE(face_selected);
    EXPECT_EQ(domains.layout().groupOf(TestDomain::Face), domains.layout().groupOf(TestDomain::Edge));

    // Removing an item never switches domains or clears another group.
    const SelectionChange<TestDomain, kTestDomainCount> remove_prepare =
      domains.prepareSelection(TestDomain::Occ, SelectionMode::Remove, clear_domain);
    EXPECT_FALSE(remove_prepare.any());
    EXPECT_EQ(domains.activeDomain(), TestDomain::Edge);
    EXPECT_TRUE(face_selected);

    // Selecting in another group activates its domain and clears all other groups, reporting what it cleared.
    occ_selected = true;
    const SelectionChange<TestDomain, kTestDomainCount> to_occ =
      domains.prepareSelection(TestDomain::Occ, SelectionMode::Replace, clear_domain);
    EXPECT_TRUE(to_occ.activeDomainChanged());
    EXPECT_TRUE(to_occ.domainChanged(TestDomain::Face));
    EXPECT_FALSE(to_occ.domainChanged(TestDomain::Occ));
    EXPECT_EQ(domains.activeDomain(), TestDomain::Occ);
    EXPECT_TRUE(occ_selected);
    EXPECT_FALSE(face_selected);

    // Activating the same domain is a no-op.
    const SelectionChange<TestDomain, kTestDomainCount> same = domains.activate(TestDomain::Occ, clear_domain);
    EXPECT_FALSE(same.any());
    EXPECT_TRUE(occ_selected);

    // Selecting in the already-active domain still clears every other group (a product chord may have left one
    // non-empty), while keeping the active domain unchanged.
    face_selected = true;
    const SelectionChange<TestDomain, kTestDomainCount> same_select =
      domains.prepareSelection(TestDomain::Occ, SelectionMode::Replace, clear_domain);
    EXPECT_FALSE(same_select.activeDomainChanged());
    EXPECT_TRUE(same_select.domainChanged(TestDomain::Face));
    EXPECT_FALSE(face_selected);

    // Switching back to the element group clears the placement group and reports that domain bit.
    const SelectionChange<TestDomain, kTestDomainCount> back = domains.activate(TestDomain::Face, clear_domain);
    EXPECT_TRUE(back.activeDomainChanged());
    EXPECT_TRUE(back.domainChanged(TestDomain::Occ));
    EXPECT_EQ(domains.activeDomain(), TestDomain::Face);
    EXPECT_FALSE(occ_selected);
}
