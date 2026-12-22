// The framework's catalogue helpers (gui/CommandItems.hpp): a group exists only when something is shown, a divider
// lives only between two shown entries, and an item is created only for a command the policy shows. The cases talk to
// the helpers directly, so their contract is pinned independently of any product's catalogue content.

#include <gtest/gtest.h>

#include <array>
#include <memory>

#include <QAction>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QToolButton>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/CommandArguments.hpp>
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

TEST(CommandItemsTest, ABackstagePageExistsOnlyWhenAnEntryIsShown)
{
    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"b") };

    const std::array<guifw::BackstageCommandEntry, 2> entries = {
        guifw::BackstageCommandEntry{ u8"A", guifw::Icon(), u8"a", {} },
        guifw::BackstageCommandEntry{ u8"B", guifw::Icon(), u8"b", {} },
    };

    guifw::BackstageCommandPage built = guifw::buildBackstageCommandPage(
      u8"test.page", u8"Test", guifw::Icon(), guifw::BackstagePageRole::Open, u8"test.provider", entries, policy);
    ASSERT_TRUE(built.page != nullptr);
    EXPECT_EQ(built.page->id(), vn::String(u8"test.page"));
    EXPECT_EQ(built.page->title(), vn::String(u8"Test"));
    EXPECT_EQ(built.page->role(), guifw::BackstagePageRole::Open);
    EXPECT_EQ(built.page->provider(), vn::String(u8"test.provider"));
    ASSERT_EQ(built.page->numItems(), 1);
    ASSERT_EQ(built.items.size(), 1u);
    EXPECT_EQ(built.page->itemAt(0), built.items[0].get());
    EXPECT_EQ(built.items[0]->text(), vn::String(u8"A"));
    EXPECT_EQ(built.items[0]->command(), vn::String(u8"a"));
    EXPECT_TRUE(built.items[0]->arguments().empty());

    policy.hidden = { vn::String(u8"a"), vn::String(u8"b") };
    guifw::BackstageCommandPage empty = guifw::buildBackstageCommandPage(
      u8"test.page", u8"Test", guifw::Icon(), guifw::BackstagePageRole::Open, u8"test.provider", entries, policy);
    EXPECT_EQ(empty.page, nullptr);
    EXPECT_TRUE(empty.items.empty());
    EXPECT_FALSE(static_cast<bool>(empty));
}

TEST(CommandItemsTest, ABuiltBackstagePageBindsTheFixedArgumentsAnEntryStates)
{
    const vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"kind"), vn::appfw::CommandValue(u8"round") } });
    const std::array<guifw::BackstageCommandEntry, 1> entries = {
        guifw::BackstageCommandEntry{ u8"New round", guifw::Icon(), u8"create_thing", arguments },
    };

    guifw::BackstageCommandPage built = guifw::buildBackstageCommandPage(
      u8"test.new", u8"New", guifw::Icon(), guifw::BackstagePageRole::New, u8"test.provider", entries,
      vn::appfw::CommandPolicy{});
    ASSERT_TRUE(built.page != nullptr);
    ASSERT_EQ(built.items.size(), 1u);
    EXPECT_TRUE(built.items[0]->hasArguments());
    ASSERT_TRUE(built.items[0]->arguments().value<vn::String>(u8"kind").has_value());
    EXPECT_EQ(*built.items[0]->arguments().value<vn::String>(u8"kind"), vn::String(u8"round"));
}

TEST(CommandItemsTest, AnInlineSvgIconRendersOrAnswersNullWhenUnusable)
{
    const guifw::Icon rendered = guifw::Icon::fromSvg(vn::String(
      u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><circle cx="12" cy="12" r="8"/></svg>)SVG"));
    EXPECT_FALSE(rendered.isNull());
    EXPECT_FALSE(rendered.value().pixmap(24).isNull());
    EXPECT_TRUE(guifw::Icon::fromSvg(vn::String()).isNull());
    EXPECT_TRUE(guifw::Icon::fromSvg(vn::String(u8"not svg")).isNull());
}
