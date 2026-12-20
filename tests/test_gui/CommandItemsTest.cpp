// The framework's catalogue helpers (gui/CommandItems.hpp): a group exists only when something is shown, a divider
// lives only between two shown entries, and an item is created only for a command the policy shows. The cases talk to
// the helpers directly, so their contract is pinned independently of any product's catalogue content.

#include <gtest/gtest.h>

#include <memory>

#include <QAction>
#include <QToolButton>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>

namespace guifw = vn::appfw::gui;

namespace
{

/**
 * @brief Number of command buttons a group's native panel holds, or -1 when the group has no native panel.
 *
 * @param group Group to inspect.
 * @return The button count.
 */
int buttonCount(const guifw::RibbonGroup& group)
{
    auto* widget = group.impl<QWidget>();
    return widget != nullptr ? static_cast<int>(widget->findChildren<QToolButton*>().size()) : -1;
}

/**
 * @brief Number of separators a group's native panel holds, or -1 when the group has no native panel.
 *
 * @param group Group to inspect.
 * @return The separator count.
 */
int separatorCount(const guifw::RibbonGroup& group)
{
    auto* widget = group.impl<QWidget>();
    if (widget == nullptr) {
        return -1;
    }
    int count = 0;
    for (QAction* action : widget->findChildren<QAction*>()) {
        if (action->isSeparator()) {
            ++count;
        }
    }
    return count;
}

} // namespace

TEST(CommandItemsTest, AGroupExistsOnlyWhenSomethingIsShown)
{
    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"b") };

    const std::unique_ptr<guifw::RibbonGroup> group(guifw::buildCommandGroup(
        u8"test.group", u8"Group",
        {
            { u8"A", u8":/test/a.svg", u8"a" },
            { u8"B", u8":/test/b.svg", u8"b" },
        },
        policy));

    ASSERT_NE(group, nullptr);
    EXPECT_EQ(buttonCount(*group), 1) << "the hidden entry gets no button";
}

TEST(CommandItemsTest, AGroupWithNothingShownIsNotBuilt)
{
    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"a"), vn::String(u8"b") };

    EXPECT_EQ(guifw::buildCommandGroup(
                  u8"test.group", u8"Group",
                  {
                      { u8"A", u8":/test/a.svg", u8"a" },
                      { u8"B", u8":/test/b.svg", u8"b" },
                  },
                  policy),
              nullptr);
}

TEST(CommandItemsTest, ADividerLivesOnlyBetweenTwoShownEntries)
{
    const auto separators = [](const vn::appfw::CommandPolicy& policy) {
        const std::unique_ptr<guifw::RibbonGroup> group(guifw::buildCommandGroup(
            u8"test.group", u8"Group",
            {
                { u8"A", u8":/test/a.svg", u8"a" },
                guifw::divider(),
                { u8"B", u8":/test/b.svg", u8"b" },
            },
            policy));
        return group != nullptr ? separatorCount(*group) : -1;
    };

    EXPECT_EQ(separators({}), 1) << "two shown entries with a divider between them";

    for (const char8_t* hidden : { u8"a", u8"b" }) {
        vn::appfw::CommandPolicy policy;
        policy.hidden = { vn::String(hidden) };
        EXPECT_EQ(separators(policy), 0) << "a divider needs a shown entry on each side";
    }
}

TEST(CommandItemsTest, ABackstageEntryExistsOnlyWhenTheCommandIsShown)
{
    auto page = std::make_unique<guifw::BackstagePage>();

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"a") };
    EXPECT_EQ(guifw::addBackstageCommand(*page, u8"A", u8":/test/a.svg", u8"a", policy), nullptr);
    EXPECT_EQ(page->numItems(), 0);

    ASSERT_NE(guifw::addBackstageCommand(*page, u8"A", u8":/test/a.svg", u8"a", vn::appfw::CommandPolicy{}), nullptr);
    EXPECT_EQ(page->numItems(), 1);
}
