#include <gtest/gtest.h>

#include <cstdint>
#include <utility>
#include <vector>

#include <vine/math/Vector2.hpp>
#include <vine/windowing/InputEvent.hpp>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Picker.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/Tool.hpp>

namespace
{

using vn::windowing::MouseButton;
using vn::windowing::MouseEvent;

/// A press of the left button at a pixel, the gesture every case here starts with.
MouseEvent pressAt(double x, double y)
{
    MouseEvent event;
    event.button  = MouseButton::Left;
    event.x       = x;
    event.y       = y;
    event.pressed = true;
    return event;
}

/**
 * @brief A tool that records the lifecycle calls a view makes on it, in order.
 *
 * The ORDER is what the cases assert: a cancel must arrive before the deactivation, and neither may arrive at all
 * once the view is gone.
 */
class RecordingTool final : public vn::graphics::Tool {
  public:
    void onActivate(vn::graphics::ToolContext& context) override
    {
        calls.push_back(u8"activate");
        context_ = &context;
    }

    void onDeactivate() override
    {
        calls.push_back(u8"deactivate");
        context_ = nullptr;
    }

    Claim onPress(const MouseEvent& event) override
    {
        (void)event;
        calls.push_back(u8"press");
        return Claim::OnPress;
    }

    void onMove(const MouseEvent& event) override
    {
        (void)event;
        calls.push_back(u8"move");
    }

    void onRelease(const MouseEvent& event) override
    {
        (void)event;
        calls.push_back(u8"release");
    }

    void onCancel(CancelReason reason) override
    {
        calls.push_back(reason == CancelReason::Replaced ? u8"cancel:replaced" : u8"cancel");
    }

  public:
    std::vector<vn::String> calls;

  private:
    vn::graphics::ToolContext* context_ = nullptr;
};

} // namespace

// Activating another tool ends the running gesture first: the old tool is cancelled (Replaced) and deactivated before
// the new one is activated, so no moment exists in which two tools think they are active (T6, C1).
TEST(SceneViewToolTest, ReplacingAToolEndsItsGestureFirst)
{
    auto                      view = vn::make_intrusive<vn::graphics::SceneView>();
    RecordingTool             first;
    RecordingTool             second;

    view->activateTool(&first);
    EXPECT_EQ(view->tool(), &first);

    view->pushEvent(pressAt(10.0, 10.0));
    EXPECT_TRUE(view->inputRouter().isGestureRunning());

    view->activateTool(&second);

    const std::vector<vn::String> expected_first{ u8"activate", u8"press", u8"cancel:replaced", u8"deactivate" };
    EXPECT_EQ(first.calls, expected_first);
    ASSERT_EQ(second.calls.size(), 1U);
    EXPECT_EQ(second.calls[0], u8"activate");
    EXPECT_EQ(view->tool(), &second);
    EXPECT_FALSE(view->inputRouter().isGestureRunning());
}

// A view destroyed mid-gesture calls NO tool method: the router borrows the tool, and the callback-lifetime rule says a
// destructor never runs client code (T7, R4).
TEST(SceneViewToolTest, TeardownNeverCallsTheTool)
{
    RecordingTool tool;
    {
        auto view = vn::make_intrusive<vn::graphics::SceneView>();
        view->activateTool(&tool);
        view->pushEvent(pressAt(10.0, 10.0));
        ASSERT_EQ(tool.calls.size(), 2U); // activate, press
    }

    const std::vector<vn::String> expected{ u8"activate", u8"press" };
    EXPECT_EQ(tool.calls, expected) << "destroying the view reports nothing to the tool";
}

// An owner that deactivates first gets both calls, while every participant is still whole - which is the shape the
// product view uses before it dies (T7).
TEST(SceneViewToolTest, DeactivatingBeforeTeardownReportsCancelAndDeactivate)
{
    RecordingTool tool;
    {
        auto view = vn::make_intrusive<vn::graphics::SceneView>();
        view->activateTool(&tool);
        view->pushEvent(pressAt(10.0, 10.0));
        view->deactivateTool();
        EXPECT_EQ(view->tool(), nullptr);
    }

    // The default "cancel" spelling covers every reason except Replaced, which the replacement case above owns.
    const std::vector<vn::String> expected{ u8"activate", u8"press", u8"cancel", u8"deactivate" };
    EXPECT_EQ(tool.calls, expected);
}

// A view with no tool navigates exactly as it did before this protocol existed: the press reaches the default orbit
// manipulator, which the view creates lazily (R3).
TEST(SceneViewToolTest, AViewWithNoToolStillNavigates)
{
    auto view = vn::make_intrusive<vn::graphics::SceneView>();
    ASSERT_NE(view->manipulator(), nullptr) << "the lazy default manipulator still exists";

    view->pushEvent(pressAt(10.0, 10.0));
    EXPECT_EQ(view->tool(), nullptr);
    EXPECT_FALSE(view->inputRouter().isGestureRunning());
}

// The tool reads the picture the user SEES, not only the live camera: the context answers the presented snapshot, so a
// tool that builds its own picker (a different mask, a handle query first) can aim with the same picture (`C6`,
// `graphics-threading.md` N17). The picker's own use of it is pinned by `PickerTest.APickUsesThePresentedPicture`.
TEST(SceneViewToolTest, TheToolSeesThePictureTheUserSees)
{
    auto view = vn::make_intrusive<vn::graphics::SceneView>();

    auto picture_camera = vn::make_intrusive<vn::graphics::Camera>();
    picture_camera->lookAt(vn::math::Vec3d(3.0, 4.0, 5.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    const vn::graphics::CameraSnapshot picture = vn::graphics::CameraSnapshot::of(*picture_camera);
    view->setPresentedCamera(picture);

    struct Seen
    {
        bool           present = false;
        vn::math::Vec3d eye{};
    } seen;

    class PictureTool final : public vn::graphics::Tool {
      public:
        explicit PictureTool(Seen& seen)
          : seen_(&seen)
        {}

        void onActivate(vn::graphics::ToolContext& context) override
        {
            seen_->present = context.presentedCamera().present;
            seen_->eye     = context.presentedCamera().eye;
        }

        void onDeactivate() override {}

        Claim onPress(const MouseEvent&) override
        {
            return Claim::None;
        }

        void onMove(const MouseEvent&) override {}

        void onRelease(const MouseEvent&) override {}

        void onCancel(CancelReason) override {}

      private:
        Seen* seen_ = nullptr;
    } tool(seen);

    view->activateTool(&tool);

    EXPECT_TRUE(seen.present) << "the view states the picture its pointer queries aim with";
    EXPECT_DOUBLE_EQ(seen.eye.x, picture.eye.x);
    EXPECT_DOUBLE_EQ(seen.eye.y, picture.eye.y);
    EXPECT_DOUBLE_EQ(seen.eye.z, picture.eye.z);
}

// The tool a view activates reads the view's OWN live facts: the pixel extent is the size the view was given, so a
// pick and the camera answer about one picture (T3 of the picker, seen from the view).
TEST(SceneViewToolTest, TheToolReadsTheViewsOwnExtent)
{
    auto view = vn::make_intrusive<vn::graphics::SceneView>();
    view->resize(640, 480, 1.0);

    vn::math::Vec2i seen{ 0, 0 };
    class ExtentTool final : public vn::graphics::Tool {
      public:
        explicit ExtentTool(vn::math::Vec2i& out)
          : out_(&out)
        {}

        void onActivate(vn::graphics::ToolContext& context) override
        {
            *out_ = context.pixelExtent();
        }

        void onDeactivate() override {}

        Claim onPress(const MouseEvent&) override
        {
            return Claim::None;
        }

        void onMove(const MouseEvent&) override {}

        void onRelease(const MouseEvent&) override {}

        void onCancel(CancelReason) override {}

      private:
        vn::math::Vec2i* out_ = nullptr;
    } tool(seen);

    view->activateTool(&tool);

    EXPECT_EQ(seen.x, 640);
    EXPECT_EQ(seen.y, 480);
}
