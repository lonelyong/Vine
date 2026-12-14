#include <gtest/gtest.h>

#include <QComboBox>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/gui/RibbonComboBox.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>

namespace guifw = vn::appfw::gui;

TEST(RibbonComboBoxTest, ItemsCarryAStableIdAndOnlyAUserPickRaisesTheEvent)
{
    guifw::RibbonComboBox combo;
    int                  selections = 0;
    combo.selection_changed.connect([&selections](guifw::RibbonComboBox&, vn::EventArgs&) { ++selections; }).detach();

    combo.addItem(guifw::Icon(u8":/meshstudio/icons/frame.svg"), u8"Turntable", u8"orbit");
    combo.addItem(u8"Trackball", u8"trackball");
    ASSERT_EQ(combo.itemCount(), 2);
    ASSERT_EQ(combo.findId(u8"trackball"), 1);
    EXPECT_TRUE(combo.itemId(0) == vn::String(u8"orbit"));
    EXPECT_FALSE(combo.itemIcon(0).isNull()) << "the icon overload carries the entry's icon";
    EXPECT_TRUE(combo.itemIcon(1).isNull()) << "an icon-less entry stays text-only";

    // A programmatic write mirrors external state; it must not look like a user choice.
    combo.setCurrentIndex(1);
    EXPECT_TRUE(combo.currentId() == vn::String(u8"trackball"));
    EXPECT_EQ(selections, 0) << "a mirror write is not a user choice";

    // What a click or the keyboard lands as does raise it.
    auto* native = combo.impl<QComboBox>();
    ASSERT_NE(native, nullptr);
    native->setCurrentIndex(0);
    EXPECT_EQ(selections, 1);
    EXPECT_TRUE(combo.currentId() == vn::String(u8"orbit"));
}

TEST(RibbonComboBoxTest, AGroupPlacesItAsAControl)
{
    guifw::RibbonGroup group;
    auto*              combo = new guifw::RibbonComboBox();
    combo->addItem(u8"One", u8"one");
    combo->addItem(u8"Two", u8"two");

    group.addComboBox(combo, guifw::RibbonItemSize::Small);

    const auto boxes = group.impl<QWidget>()->findChildren<QComboBox*>();
    ASSERT_EQ(boxes.size(), 1);
    EXPECT_EQ(boxes.front()->count(), 2);
}
