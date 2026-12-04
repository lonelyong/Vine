// The module's whole surface: platform-neutral event values. What these cases pin is the part a consumer reads
// without looking at the header again - the defaults every value starts at, and the positional order a consumer's
// aggregate initialization relies on. There is no window object here to test: the read-only window context was
// removed when no host implemented it (`window-design.md` 9.2), so the module carries the vocabulary `graphics` and
// the GUI host exchange.

#include <gtest/gtest.h>

#include <vine/window/InputEvent.hpp>
#include <vine/window/KeyCode.hpp>
#include <vine/window/MouseButton.hpp>

namespace
{

using vn::testFlag;
using vn::window::KeyCode;
using vn::window::ModifierKey;
using vn::window::MouseButton;

} // namespace

TEST(WindowVocabularyTest, EventValuesStartAtTheirDocumentedDefaults)
{
    const vn::window::KeyEvent key;
    EXPECT_EQ(key.code, KeyCode::Unknown);
    EXPECT_EQ(key.modifiers, ModifierKey::None);
    EXPECT_FALSE(key.pressed);
    EXPECT_FALSE(key.repeat) << "repeat marks an auto-repeat press, not a press count";

    const vn::window::MouseEvent mouse;
    EXPECT_EQ(mouse.button, MouseButton::None) << "a pure move names no button";
    EXPECT_EQ(mouse.modifiers, ModifierKey::None);
    EXPECT_DOUBLE_EQ(mouse.x, 0.0);
    EXPECT_DOUBLE_EQ(mouse.y, 0.0);
    EXPECT_DOUBLE_EQ(mouse.dx, 0.0);
    EXPECT_DOUBLE_EQ(mouse.dy, 0.0);
    EXPECT_FALSE(mouse.pressed);

    const vn::window::ScrollEvent scroll;
    EXPECT_DOUBLE_EQ(scroll.deltaX, 0.0);
    EXPECT_DOUBLE_EQ(scroll.deltaY, 0.0);
    EXPECT_DOUBLE_EQ(scroll.x, 0.0) << "the cursor position a shared surface routes by";
    EXPECT_DOUBLE_EQ(scroll.y, 0.0);

    const vn::window::ResizeEvent resize;
    EXPECT_EQ(resize.width, 0);
    EXPECT_EQ(resize.height, 0);
}

TEST(WindowVocabularyTest, ResizeEventTakesWidthThenHeight)
{
    // Positional by contract: `SceneView` builds it as `ResizeEvent{ width, height }`, so a swapped member would
    // resize every view the wrong way round without any compiler complaint.
    const vn::window::ResizeEvent event{ 800, 600 };
    EXPECT_EQ(event.width, 800);
    EXPECT_EQ(event.height, 600);
}

TEST(WindowVocabularyTest, ModifierKeysCombineAsBitFlags)
{
    const auto shift_and_control = ModifierKey::Shift | ModifierKey::Control;

    EXPECT_TRUE(testFlag(shift_and_control, ModifierKey::Shift));
    EXPECT_TRUE(testFlag(shift_and_control, ModifierKey::Control));
    EXPECT_FALSE(testFlag(shift_and_control, ModifierKey::Alt));
    EXPECT_FALSE(testFlag(ModifierKey::None, ModifierKey::Shift));
}

TEST(WindowVocabularyTest, MouseButtonsKeepTheirThumbButtons)
{
    // Four distinct values plus `None`: XButton1/2 are forward/back on a five-button mouse, not aliases of the
    // primary buttons.
    EXPECT_NE(MouseButton::XButton1, MouseButton::XButton2);
    EXPECT_NE(MouseButton::XButton1, MouseButton::Left);
    EXPECT_NE(MouseButton::XButton2, MouseButton::Right);
    EXPECT_EQ(MouseButton::None, static_cast<MouseButton>(0));
}
