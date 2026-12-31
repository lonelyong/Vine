#include <gtest/gtest.h>

#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#include <vine/math/Vector2.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <vine/windowing/KeyCode.hpp>

#include <vine/graphics/CameraManipulator.hpp>
#include <vine/graphics/InputRouter.hpp>
#include <vine/graphics/Tool.hpp>

namespace
{

using vn::windowing::KeyCode;
using vn::windowing::ModifierKey;
using vn::windowing::MouseButton;
using vn::windowing::MouseEvent;

/// A press of a button at a pixel.
MouseEvent pressAt(double x, double y, MouseButton button = MouseButton::Left, ModifierKey modifiers = ModifierKey::None)
{
    MouseEvent event;
    event.button    = button;
    event.modifiers = modifiers;
    event.x         = x;
    event.y         = y;
    event.pressed   = true;
    return event;
}

/// A pointer move: the event vocabulary names no button for one (see InputEvent).
MouseEvent moveTo(double x, double y)
{
    MouseEvent event;
    event.x = x;
    event.y = y;
    return event;
}

/// A release of a button at a pixel.
MouseEvent releaseAt(double x, double y, MouseButton button = MouseButton::Left)
{
    MouseEvent event;
    event.button  = button;
    event.x       = x;
    event.y       = y;
    event.pressed = false;
    return event;
}

/// A key press of @p code.
vn::windowing::KeyEvent keyDown(KeyCode code)
{
    vn::windowing::KeyEvent event;
    event.code    = code;
    event.pressed = true;
    return event;
}

/**
 * @brief Records every navigation call, so "who received this gesture" is one comparison.
 *
 * It drives no camera at all: the subject here is the router's arbitration, and a camera that moved would only add
 * a second reason a test could fail.
 */
class RecordingManipulator final : public vn::graphics::CameraManipulator {
  public:
    RecordingManipulator()
      : CameraManipulator(nullptr)
    {}

  public:
    void apply() override {}

    void onMousePress(const MouseEvent& event) override
    {
        presses.emplace_back(event.x, event.y);
    }

    void onMouseMove(const MouseEvent& event) override
    {
        moves.emplace_back(event.x, event.y);
    }

    void onMouseRelease(const MouseEvent& event) override
    {
        releases.emplace_back(event.x, event.y);
    }

    void onScroll(const vn::windowing::ScrollEvent& event) override
    {
        scroll_delta += event.deltaY;
    }

    void onKeyDown(const vn::windowing::KeyEvent& event) override
    {
        keys_down.push_back(event.code);
    }

    void onKeyUp(const vn::windowing::KeyEvent& event) override
    {
        keys_up.push_back(event.code);
    }

    void onResize(const vn::windowing::ResizeEvent& event) override
    {
        resizes.emplace_back(event.width, event.height);
    }

  public:
    std::vector<std::pair<double, double>> presses;
    std::vector<std::pair<double, double>> moves;
    std::vector<std::pair<double, double>> releases;
    std::vector<std::pair<int, int>>       resizes;
    std::vector<KeyCode>                   keys_down;
    std::vector<KeyCode>                   keys_up;
    double                                 scroll_delta = 0.0;
};

/// A tool that answers one fixed claim and records what it was told. With @p claims_button it claims THAT button only,
/// which is what a press tool does: the other buttons stay navigation's (a real pick tool names the left button).
class RecordingTool final : public vn::graphics::Tool {
  public:
    explicit RecordingTool(Claim claim, MouseButton claims_button = MouseButton::None)
      : claim_(claim)
      , claims_button_(claims_button)
    {}

  public:
    void onActivate(vn::graphics::ToolContext& context) override
    {
        ++activations;
        context_ = &context;
    }

    void onDeactivate() override
    {
        ++deactivations;
        context_ = nullptr;
    }

    Claim onPress(const MouseEvent& event) override
    {
        presses.emplace_back(event.x, event.y);
        if (claims_button_ != MouseButton::None && event.button != claims_button_) {
            return Claim::None;
        }
        return claim_;
    }

    void onMove(const MouseEvent& event) override
    {
        moves.emplace_back(event.x, event.y);
    }

    void onRelease(const MouseEvent& event) override
    {
        releases.emplace_back(event.x, event.y);
    }

    void onScroll(const vn::windowing::ScrollEvent& event) override
    {
        scrolls += event.deltaY;
    }

    bool onKey(const vn::windowing::KeyEvent& event) override
    {
        keys.push_back(event.code);
        return consumes_keys;
    }

    void onCancel(CancelReason reason) override
    {
        cancels.push_back(reason);
    }

  public:
    bool                                 consumes_keys = false;
    int                                  activations   = 0;
    int                                  deactivations = 0;
    double                               scrolls       = 0.0;
    std::vector<std::pair<double, double>> presses;
    std::vector<std::pair<double, double>> moves;
    std::vector<std::pair<double, double>> releases;
    std::vector<CancelReason>            cancels;
    std::vector<KeyCode>                 keys;

  private:
    Claim                                  claim_;
    MouseButton                            claims_button_ = MouseButton::None;
    vn::graphics::ToolContext*             context_       = nullptr;
};

/**
 * @brief The live queries a tool reads; the router never asks them, so the answers only have to exist.
 */
class NullContext final : public vn::graphics::ToolContext {
  public:
    vn::rptr<vn::graphics::Camera> camera() const override
    {
        return nullptr;
    }

    vn::rptr<vn::graphics::Scene> scene() const override
    {
        return nullptr;
    }

    vn::math::Vec2i pixelExtent() const override
    {
        return vn::math::Vec2i(800, 600);
    }

    const vn::graphics::CameraSnapshot& presentedCamera() const override
    {
        return presented_;
    }

  private:
    vn::graphics::CameraSnapshot presented_{};
};

} // namespace

// A press the tool CAPTURES is the tool's for its whole gesture: every move and the release reach it, and navigation
// receives nothing at all (C2, R2).
TEST(InputRouterTest, AClaimedDragNeverReachesNavigation)
{
    RecordingManipulator        manipulator;
    RecordingTool               tool(vn::graphics::Tool::Claim::OnPress);
    NullContext                 context;
    vn::graphics::InputRouter   router(&manipulator);

    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(moveTo(130.0, 120.0));
    router.pushEvent(moveTo(160.0, 140.0));
    router.pushEvent(releaseAt(160.0, 140.0));

    EXPECT_EQ(tool.presses.size(), 1U);
    EXPECT_EQ(tool.moves.size(), 2U);
    EXPECT_EQ(tool.releases.size(), 1U);
    EXPECT_TRUE(tool.cancels.empty());
    EXPECT_TRUE(manipulator.presses.empty()) << "a captured press never reaches navigation";
    EXPECT_TRUE(manipulator.moves.empty());
    EXPECT_TRUE(manipulator.releases.empty());
}

// A press the tool DECLINES is navigation's unchanged, and while that drag runs the pointer is captured by it - so the
// tool is not offered the moves as hover either (R1, R3).
TEST(InputRouterTest, ADeclinedPressOrbits)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::None);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(moveTo(130.0, 120.0));
    router.pushEvent(releaseAt(130.0, 120.0));

    ASSERT_EQ(manipulator.presses.size(), 1U);
    EXPECT_DOUBLE_EQ(manipulator.presses[0].first, 100.0);
    ASSERT_EQ(manipulator.moves.size(), 1U);
    EXPECT_DOUBLE_EQ(manipulator.releases.size(), 1U);
    EXPECT_TRUE(tool.moves.empty()) << "a navigating drag is not hover";
}

// A release-claimed press that ends within the slop is the tool's click, and the camera never moved (T3, R7).
TEST(InputRouterTest, AClickWithinTheSlopCommitsWithoutMoving)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnRelease);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(moveTo(101.0, 101.0)); // inside the slop: still a click
    router.pushEvent(releaseAt(102.0, 101.0));

    EXPECT_EQ(tool.releases.size(), 1U);
    EXPECT_TRUE(tool.cancels.empty());
    EXPECT_TRUE(manipulator.presses.empty()) << "a click is not a camera move";
    EXPECT_TRUE(manipulator.moves.empty());
    EXPECT_TRUE(manipulator.releases.empty());
}

// The first move beyond the slop cancels the armed click ONCE and hands the drag to navigation, replayed from the
// PRESS pixel: the manipulator reads absolute positions, so press-then-move is exactly the drag the user made (T4).
TEST(InputRouterTest, AClickThatBecomesADragCancelsAndOrbits)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnRelease);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(moveTo(140.0, 100.0));

    ASSERT_EQ(tool.cancels.size(), 1U);
    EXPECT_EQ(tool.cancels[0], vn::graphics::Tool::CancelReason::Abandoned);
    EXPECT_TRUE(tool.moves.empty()) << "the tool does not see the motion that took the gesture away";

    ASSERT_EQ(manipulator.presses.size(), 1U);
    EXPECT_DOUBLE_EQ(manipulator.presses[0].first, 100.0) << "replayed from the press pixel, not the current one";
    ASSERT_EQ(manipulator.moves.size(), 1U);
    EXPECT_DOUBLE_EQ(manipulator.moves[0].first, 140.0);

    // The rest of the drag is navigation's, and its release ends it there.
    router.pushEvent(moveTo(180.0, 100.0));
    router.pushEvent(releaseAt(180.0, 100.0));
    EXPECT_EQ(tool.releases.size(), 0U) << "the cancelled gesture has had its one terminal call";
    EXPECT_EQ(tool.cancels.size(), 1U);
    EXPECT_EQ(manipulator.releases.size(), 1U);
}

// A release beyond the slop with NO move event still ends the armed click once, then plays the drag for navigation.
TEST(InputRouterTest, AReleaseBeyondSlopWithoutMotionCancelsTheArmedClick)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnRelease);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);
    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(releaseAt(160.0, 100.0)); // no move was delivered between press and release

    ASSERT_EQ(tool.cancels.size(), 1U);
    EXPECT_EQ(tool.cancels[0], vn::graphics::Tool::CancelReason::Abandoned);
    EXPECT_TRUE(tool.releases.empty()) << "the gesture ended once with onCancel, not also with onRelease";
    EXPECT_EQ(manipulator.presses.size(), 1U) << "the drag is replayed from the press pixel";
    EXPECT_DOUBLE_EQ(manipulator.presses[0].first, 100.0);
    ASSERT_EQ(manipulator.releases.size(), 1U);
    EXPECT_DOUBLE_EQ(manipulator.releases[0].first, 160.0);
}

// A captured tool gesture on one button and a navigation drag on another both see their motion.
TEST(InputRouterTest, AToolGestureAndANavigationDragEachSeeTheMotion)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress, MouseButton::Left);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);
    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0, MouseButton::Right)); // navigation's drag
    router.pushEvent(pressAt(120.0, 120.0, MouseButton::Left));  // tool captures its own button
    ASSERT_EQ(manipulator.presses.size(), 1U);
    ASSERT_TRUE(router.isGestureRunning());

    router.pushEvent(moveTo(140.0, 130.0));
    ASSERT_EQ(tool.moves.size(), 1U) << "the captured tool sees every move";
    EXPECT_DOUBLE_EQ(tool.moves[0].first, 140.0);
    ASSERT_EQ(manipulator.moves.size(), 1U) << "navigation's drag also sees its motion";
    EXPECT_DOUBLE_EQ(manipulator.moves[0].first, 140.0);

    router.pushEvent(releaseAt(140.0, 130.0, MouseButton::Right));
    EXPECT_EQ(manipulator.releases.size(), 1U);
    router.pushEvent(releaseAt(140.0, 130.0, MouseButton::Left));
    EXPECT_EQ(tool.releases.size(), 1U);
}

// A held button owned by nobody is never a navigation move and never hover, even when a manipulator exists.
TEST(InputRouterTest, AButtonOwnedByNobodyIsNeitherHoverNorANavigationMove)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress, MouseButton::Left);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);
    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0, MouseButton::Left)); // tool captures
    router.pushEvent(pressAt(100.0, 100.0, MouseButton::Right)); // second button while a gesture is in flight: nobody's
    ASSERT_TRUE(router.isGestureRunning());

    router.pushEvent(moveTo(130.0, 110.0));
    ASSERT_EQ(tool.moves.size(), 1U) << "the captured tool still receives the move";
    EXPECT_TRUE(manipulator.moves.empty()) << "a held button nobody owns is not hover or a navigation drag";
    EXPECT_TRUE(manipulator.presses.empty());

    router.pushEvent(releaseAt(130.0, 110.0, MouseButton::Right));
    EXPECT_TRUE(manipulator.releases.empty()) << "nobody's press owes no release";
    router.pushEvent(releaseAt(130.0, 110.0, MouseButton::Left));
    EXPECT_EQ(tool.releases.size(), 1U);
}

// Escape cancels the gesture the router is holding, and the release that follows reaches nobody: the gesture ended
// exactly once, with nothing committed (T5, C4).
TEST(InputRouterTest, EscapeCancelsAndChangesNothing)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnRelease);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(keyDown(KeyCode::Escape));
    router.pushEvent(releaseAt(100.0, 100.0));

    ASSERT_EQ(tool.cancels.size(), 1U);
    EXPECT_EQ(tool.cancels[0], vn::graphics::Tool::CancelReason::Escape);
    EXPECT_TRUE(tool.releases.empty()) << "a cancelled gesture never commits";
    EXPECT_TRUE(manipulator.presses.empty());
    EXPECT_TRUE(manipulator.releases.empty());
}

// A button-less move with no gesture in flight is HOVER: it reaches the active tool (and then navigation, which has no
// drag to steer), and it can neither end a gesture nor paint one (T12, C10).
TEST(InputRouterTest, AnUncapturedMoveReachesTheToolAsHover)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnRelease);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.activateTool(&tool, &context);

    router.pushEvent(moveTo(50.0, 60.0));
    ASSERT_EQ(tool.moves.size(), 1U) << "hover reaches the tool before any press";
    EXPECT_EQ(manipulator.moves.size(), 1U) << "and navigation still sees the move (harmless with no drag)";

    // An armed click, by contrast, is the router's until it ends: the tool sees none of its motion.
    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(moveTo(101.0, 101.0));
    EXPECT_EQ(tool.moves.size(), 1U);
    EXPECT_EQ(manipulator.moves.size(), 1U);
}

// "Uncaptured" is a statement about the POINTER, not about who owns the press: with no manipulator a declined press
// belongs to nobody, and its motion is still not hover - a tool that paints on hover would otherwise paint under a
// held button (C10).
TEST(InputRouterTest, AButtonDownIsNeverHover)
{
    RecordingTool             tool(vn::graphics::Tool::Claim::None);
    NullContext               context;
    vn::graphics::InputRouter router; // no manipulator: nobody owns the press

    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(moveTo(110.0, 100.0));
    EXPECT_TRUE(tool.moves.empty()) << "a held button is a drag nobody owns, not a hover";

    router.pushEvent(releaseAt(110.0, 100.0));
    router.pushEvent(moveTo(120.0, 100.0));
    ASSERT_EQ(tool.moves.size(), 1U) << "after the release a move is hover again";
    EXPECT_DOUBLE_EQ(tool.moves[0].first, 120.0);
}

// A surface that loses focus ends the gesture before the release can go missing - the tool is told why (T16, C12).
TEST(InputRouterTest, FocusLossCancelsTheGesture)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0));
    ASSERT_TRUE(router.isGestureRunning());
    router.cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    EXPECT_FALSE(router.isGestureRunning());

    ASSERT_EQ(tool.cancels.size(), 1U);
    EXPECT_EQ(tool.cancels[0], vn::graphics::Tool::CancelReason::FocusLost);

    // The release that arrives afterwards belongs to a gesture that already ended.
    router.pushEvent(releaseAt(100.0, 100.0));
    EXPECT_TRUE(tool.releases.empty());
    EXPECT_TRUE(manipulator.releases.empty());
}

// The same door keeps NAVIGATION honest: a lost surface hands the manipulator the release it will never receive, or it
// would go on steering the camera on later hover moves.
TEST(InputRouterTest, ALostSurfaceEndsNavigationsDrag)
{
    RecordingManipulator      manipulator;
    vn::graphics::InputRouter router(&manipulator); // no tool: navigation only

    router.pushEvent(pressAt(100.0, 100.0, MouseButton::Right));
    router.pushEvent(moveTo(120.0, 100.0));
    ASSERT_EQ(manipulator.presses.size(), 1U);

    router.cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    ASSERT_EQ(manipulator.releases.size(), 1U);
    EXPECT_EQ(manipulator.releases[0].first, 120.0) << "the release is synthesised at the last known position";
}

// The wheel belongs to the captured gesture - a gesture has one owner, so no zoom happens underneath a tool that
// claimed the press. It is navigation's while no gesture is captured.
TEST(InputRouterTest, ACapturedGestureOwnsTheWheel)
{
    RecordingManipulator         manipulator;
    RecordingTool                tool(vn::graphics::Tool::Claim::OnPress);
    NullContext                  context;
    vn::graphics::InputRouter    router(&manipulator);
    vn::windowing::ScrollEvent      wheel;
    wheel.deltaY = 2.0;

    router.activateTool(&tool, &context);
    router.pushEvent(pressAt(100.0, 100.0));
    router.pushEvent(wheel);
    EXPECT_DOUBLE_EQ(tool.scrolls, 2.0);
    EXPECT_DOUBLE_EQ(manipulator.scroll_delta, 0.0);

    router.pushEvent(releaseAt(100.0, 100.0));
    router.pushEvent(wheel);
    EXPECT_DOUBLE_EQ(manipulator.scroll_delta, 2.0) << "after the gesture, navigation zooms again";

    // An ARMED click owns the gesture too: a wheel step during it neither zooms nor reaches the tool.
    RecordingTool             click_tool(vn::graphics::Tool::Claim::OnRelease);
    vn::graphics::InputRouter armed(&manipulator);
    armed.activateTool(&click_tool, &context);
    armed.pushEvent(pressAt(50.0, 50.0));
    armed.pushEvent(wheel);
    EXPECT_DOUBLE_EQ(manipulator.scroll_delta, 2.0) << "no zoom while a click is armed";
    EXPECT_DOUBLE_EQ(click_tool.scrolls, 0.0) << "and the armed click is not a gesture yet";
}

// A tool that consumes a key keeps it; an unconsumed key is navigation's, unchanged.
TEST(InputRouterTest, AKeyGoesToTheToolFirstAndThenToNavigation)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::None);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.activateTool(&tool, &context);

    router.pushEvent(keyDown(KeyCode::W));
    EXPECT_EQ(manipulator.keys_down.size(), 1U) << "not consumed: navigation sees the key";

    tool.consumes_keys = true;
    router.pushEvent(keyDown(KeyCode::Escape));
    EXPECT_EQ(tool.keys.size(), 2U);
    EXPECT_EQ(manipulator.keys_down.size(), 1U) << "a consumed key never reaches navigation";
}

// Activating another tool ends the previous gesture first: one cancel, one deactivate, one activate (C1, C5).
TEST(InputRouterTest, ActivatingAnotherToolEndsTheGestureFirst)
{
    RecordingManipulator      manipulator;
    RecordingTool             first(vn::graphics::Tool::Claim::OnPress);
    RecordingTool             second(vn::graphics::Tool::Claim::OnPress);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.activateTool(&first, &context);
    router.pushEvent(pressAt(10.0, 10.0));
    ASSERT_TRUE(router.isGestureRunning());

    router.activateTool(&second, &context);

    ASSERT_EQ(first.cancels.size(), 1U);
    EXPECT_EQ(first.cancels[0], vn::graphics::Tool::CancelReason::Replaced);
    EXPECT_EQ(first.deactivations, 1);
    EXPECT_EQ(second.activations, 1);
    EXPECT_EQ(router.tool(), &second);
    EXPECT_FALSE(router.isGestureRunning());
}

// Activating a tool ends a TOOL gesture only: navigation's own drag keeps its press, because the router still owes it a
// release - synthesising one here would stop the camera under the user's hand.
TEST(InputRouterTest, ActivatingAToolLeavesNavigationsDragAlone)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);

    router.pushEvent(pressAt(100.0, 100.0));
    ASSERT_EQ(manipulator.presses.size(), 1U);

    router.activateTool(&tool, &context);
    EXPECT_TRUE(manipulator.releases.empty()) << "navigation's drag is not ended by a tool activation";

    router.pushEvent(releaseAt(100.0, 100.0));
    EXPECT_EQ(manipulator.releases.size(), 1U) << "its release still arrives";
}

// Deactivating without a gesture is not a cancel: a tool that never started one is only deactivated (C5).
TEST(InputRouterTest, DeactivatingWithoutAGestureIsNotACancel)
{
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress);
    NullContext               context;
    vn::graphics::InputRouter router;

    router.activateTool(&tool, &context);
    router.deactivateTool();

    EXPECT_TRUE(tool.cancels.empty());
    EXPECT_EQ(tool.deactivations, 1);
    EXPECT_EQ(router.tool(), nullptr);
}

// Re-activating the pair that is already active reports nothing: an owner may call it on every rebuild (C5).
TEST(InputRouterTest, ActivatingTheSameToolAgainReportsNothing)
{
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress);
    NullContext               context;
    vn::graphics::InputRouter router;

    router.activateTool(&tool, &context);
    router.activateTool(&tool, &context);

    EXPECT_EQ(tool.activations, 1);
    EXPECT_EQ(tool.deactivations, 0);
}

// A tool with no context is a caller contract violation: a tool that cannot read the camera, scene or size is not
// usable, and the router says so instead of returning a bool the caller has to interpret. An earlier activation is
// left alone. A null tool deactivates whatever is active.
TEST(InputRouterTest, AContextIsRequiredForAnActivation)
{
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress);
    RecordingTool             second(vn::graphics::Tool::Claim::OnPress);
    NullContext               context;
    vn::graphics::InputRouter router;

    EXPECT_THROW(router.activateTool(&tool, nullptr), std::invalid_argument);
    EXPECT_EQ(router.tool(), nullptr);
    EXPECT_EQ(tool.activations, 0);

    router.activateTool(&tool, &context);
    router.activateTool(&tool, &context); // the same activation is a no-op
    EXPECT_EQ(tool.activations, 1);

    EXPECT_THROW(router.activateTool(&second, nullptr), std::invalid_argument)
        << "a refused activation leaves the existing one live";
    EXPECT_EQ(router.tool(), &tool);
    EXPECT_EQ(tool.activations, 1);
    EXPECT_EQ(tool.deactivations, 0);
    EXPECT_EQ(second.activations, 0);

    router.activateTool(nullptr, &context); // a null tool deactivates
    EXPECT_EQ(router.tool(), nullptr);
    EXPECT_EQ(tool.deactivations, 1);
}

// A NAVIGATION DRAG ENDS WHEN ITS OWN BUTTON IS LET GO - even though a press of another button armed a tool click
// meanwhile. Ownership is per button, so neither handler swallows the other's release.
TEST(InputRouterTest, NavigationsReleaseArrivesWhileAToolClickIsArmed)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnRelease, MouseButton::Left);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);
    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0, MouseButton::Right));   // navigation's drag starts
    router.pushEvent(pressAt(120.0, 120.0, MouseButton::Left));    // the tool arms a click meanwhile
    router.pushEvent(releaseAt(120.0, 120.0, MouseButton::Right)); // navigation's release, mid-click

    ASSERT_EQ(manipulator.presses.size(), 1U);
    ASSERT_EQ(manipulator.releases.size(), 1U) << "the camera drag ends when its button is released";
    EXPECT_DOUBLE_EQ(manipulator.releases[0].first, 120.0);
    EXPECT_TRUE(tool.releases.empty()) << "the armed click has not been released yet";
    EXPECT_TRUE(router.isGestureRunning()) << "the armed click is still the router's";

    router.pushEvent(releaseAt(120.0, 120.0, MouseButton::Left));
    EXPECT_EQ(tool.releases.size(), 1U) << "and the click is still the tool's";
}

// The same with a CAPTURED tool gesture: navigation's release still arrives, because it owns a different button.
TEST(InputRouterTest, NavigationsReleaseArrivesWhileAToolGestureIsCaptured)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress, MouseButton::Left);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);
    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0, MouseButton::Right)); // navigation's drag starts
    router.pushEvent(pressAt(120.0, 120.0, MouseButton::Left));  // the tool captures its own button
    ASSERT_TRUE(router.isGestureRunning());

    router.pushEvent(releaseAt(120.0, 120.0, MouseButton::Right));
    ASSERT_EQ(manipulator.releases.size(), 1U) << "a captured gesture does not swallow navigation's release";
    EXPECT_TRUE(tool.releases.empty()) << "the tool's own button is still down";

    router.pushEvent(releaseAt(130.0, 120.0, MouseButton::Left));
    EXPECT_EQ(tool.releases.size(), 1U);
    EXPECT_EQ(manipulator.releases.size(), 1U);
    EXPECT_FALSE(router.isGestureRunning());
}

// A lost surface ends BOTH: the tool's gesture is cancelled with the reason, and navigation is handed the release it
// will never receive - no drag survives a lost pointer.
TEST(InputRouterTest, FocusLossEndsBothAToolGestureAndANavigationDrag)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress, MouseButton::Left);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);
    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0, MouseButton::Right));
    router.pushEvent(pressAt(120.0, 120.0, MouseButton::Left));
    router.pushEvent(moveTo(140.0, 120.0));

    router.cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);

    ASSERT_EQ(tool.cancels.size(), 1U);
    EXPECT_EQ(tool.cancels[0], vn::graphics::Tool::CancelReason::FocusLost);
    ASSERT_EQ(manipulator.releases.size(), 1U) << "navigation's drag ends too";
    EXPECT_FALSE(router.isGestureRunning());

    // Nothing is down as far as the router knows: the next move is hover again, and the late release reaches nobody.
    router.pushEvent(releaseAt(140.0, 120.0, MouseButton::Right));
    EXPECT_EQ(manipulator.releases.size(), 1U);
    router.pushEvent(releaseAt(140.0, 120.0, MouseButton::Left));
    EXPECT_TRUE(tool.releases.empty());
}

// A press of another button during a tool gesture belongs to NOBODY: the tool holds one gesture, and navigation is
// not owed a drag the user did not ask for - but the button is down, so its motion is not hover either.
TEST(InputRouterTest, APressOfAnotherButtonDuringAToolGestureBelongsToNobody)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool(vn::graphics::Tool::Claim::OnPress, MouseButton::Left);
    NullContext               context;
    vn::graphics::InputRouter router(&manipulator);
    router.activateTool(&tool, &context);

    router.pushEvent(pressAt(100.0, 100.0, MouseButton::Left));
    router.pushEvent(pressAt(120.0, 120.0, MouseButton::Right));
    EXPECT_TRUE(manipulator.presses.empty()) << "the second press is not navigation's";

    router.pushEvent(releaseAt(120.0, 120.0, MouseButton::Right));
    EXPECT_TRUE(manipulator.releases.empty()) << "its release reaches nobody";
    EXPECT_TRUE(router.isGestureRunning()) << "the captured gesture is untouched";

    router.pushEvent(releaseAt(100.0, 100.0, MouseButton::Left));
    EXPECT_EQ(tool.releases.size(), 1U);
}
