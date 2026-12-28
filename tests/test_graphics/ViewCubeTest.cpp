#include <gtest/gtest.h>

#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/windowing/InputEvent.hpp>

#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/FrameContext.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/InputRouter.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/Tool.hpp>
#include <vine/graphics/ViewCube.hpp>
#include <vine/graphics/ViewInputRegion.hpp>
#include <vine/graphics/ViewNavigationChrome.hpp>
#include <vine/graphics/ViewOrientation.hpp>

namespace
{

using vn::math::Vec3d;
using vn::windowing::MouseButton;
using vn::windowing::MouseEvent;
using vn::windowing::ScrollEvent;

MouseEvent pressAt(double x, double y, MouseButton button = MouseButton::Left)
{
    MouseEvent event;
    event.button  = button;
    event.x       = x;
    event.y       = y;
    event.pressed = true;
    return event;
}

MouseEvent moveTo(double x, double y)
{
    MouseEvent event;
    event.x = x;
    event.y = y;
    return event;
}

MouseEvent releaseAt(double x, double y, MouseButton button = MouseButton::Left)
{
    MouseEvent event;
    event.button  = button;
    event.x       = x;
    event.y       = y;
    event.pressed = false;
    return event;
}

/// A view chrome context that records every orientation request.
class RecordingViewNavigation final : public vn::graphics::ViewNavigation {
  public:
    bool orientTo(const vn::graphics::ViewOrientation& orientation) override
    {
        ++requests;
        orientations.push_back(orientation);
        return true;
    }

  public:
    int                                        requests = 0;
    std::vector<vn::graphics::ViewOrientation> orientations;
};

/// A camera with a top-down view of the unit cube, used by the hit-test cases.
vn::sptr<vn::graphics::Camera> topViewSource()
{
    auto camera = vn::make_shared<vn::graphics::Camera>();
    camera->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    return camera;
}

/// Maps a world point on the +Z face to pointer coordinates through the cube's own orthographic framing camera.
std::pair<double, double> topViewPoint(const vn::graphics::ViewCube& cube, double world_x, double world_y)
{
    const auto   box    = cube.boxViewport();
    const auto   window = cube.camera()->orthographicWindow();
    if (!window.has_value() || !(window->width() > 0.0) || !(window->height() > 0.0)) {
        return { 0.0, 0.0 };
    }
    return { static_cast<double>(box.x) + (world_x - window->left) / window->width() * static_cast<double>(box.width),
             static_cast<double>(box.y) + (window->top - world_y) / window->height() * static_cast<double>(box.height) };
}

/// A recording manipulator for router tests (no camera is touched).
class RecordingManipulator final : public vn::graphics::CameraManipulator {
  public:
    RecordingManipulator()
      : CameraManipulator(nullptr)
    {}

  public:
    void apply() override
    {}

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

    void onScroll(const ScrollEvent&) override
    {}

    void onKeyDown(const vn::windowing::KeyEvent&) override
    {}

    void onKeyUp(const vn::windowing::KeyEvent&) override
    {}

    void onResize(const vn::windowing::ResizeEvent&) override
    {}

  public:
    std::vector<std::pair<double, double>> presses;
    std::vector<std::pair<double, double>> moves;
    std::vector<std::pair<double, double>> releases;
};

/// A minimal tool context for a router test (the router itself never asks these questions).
class NullToolContext final : public vn::graphics::ToolContext {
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
        return vn::math::Vec2i(400, 300);
    }

    const vn::graphics::CameraSnapshot& presentedCamera() const override
    {
        return presented_;
    }

  private:
    vn::graphics::CameraSnapshot presented_{};
};

/// A release-claiming tool that records every event it receives.
class RecordingTool final : public vn::graphics::Tool {
  public:
    void onActivate(vn::graphics::ToolContext&) override
    {}

    void onDeactivate() override
    {}

    Claim onPress(const MouseEvent& event) override
    {
        presses.emplace_back(event.x, event.y);
        return Claim::OnRelease;
    }

    void onMove(const MouseEvent& event) override
    {
        moves.emplace_back(event.x, event.y);
    }

    void onRelease(const MouseEvent& event) override
    {
        releases.emplace_back(event.x, event.y);
    }

    void onCancel(CancelReason reason) override
    {
        cancels.push_back(reason);
    }

  public:
    std::vector<std::pair<double, double>> presses;
    std::vector<std::pair<double, double>> moves;
    std::vector<std::pair<double, double>> releases;
    std::vector<CancelReason>              cancels;
};

/// A release-claiming pure input region occupying [100, 200] x [0, 100].
class RecordingViewRegion final : public vn::graphics::ViewInputRegion {
  public:
    bool contains(double x, double y) const override
    {
        return x >= 100.0 && x < 200.0 && y >= 0.0 && y < 100.0;
    }

    vn::graphics::Tool::Claim onPress(const MouseEvent& event) override
    {
        presses.emplace_back(event.x, event.y);
        if (event.button != MouseButton::Left || !contains(event.x, event.y)) {
            return vn::graphics::Tool::Claim::None;
        }
        return capture_press ? vn::graphics::Tool::Claim::OnPress : vn::graphics::Tool::Claim::OnRelease;
    }

    void onMove(const MouseEvent& event) override
    {
        moves.emplace_back(event.x, event.y);
    }

    void onRelease(const MouseEvent& event) override
    {
        releases.emplace_back(event.x, event.y);
    }

    void onCancel(vn::graphics::Tool::CancelReason reason) override
    {
        cancels.push_back(reason);
    }

    void onHoverLeave() override
    {
        ++leaves;
    }

  public:
    std::vector<std::pair<double, double>>        presses;
    std::vector<std::pair<double, double>>        moves;
    std::vector<std::pair<double, double>>        releases;
    std::vector<vn::graphics::Tool::CancelReason> cancels;
    int                                           leaves        = 0;
    bool                                          capture_press = false;
};

/// A navigation chrome wrapper that records attachment and delegates the input-region half to RecordingViewRegion.
class RecordingNavigationChrome final : public vn::graphics::ViewNavigationChrome {
  public:
    bool contains(double x, double y) const override
    {
        return region.contains(x, y);
    }

    void onAttach(vn::graphics::ViewNavigation&) override
    {
        ++attaches;
    }

    void onDetach() override
    {
        ++detaches;
    }

    vn::graphics::Tool::Claim onPress(const MouseEvent& event) override
    {
        return region.onPress(event);
    }

    void onMove(const MouseEvent& event) override
    {
        region.onMove(event);
    }

    void onRelease(const MouseEvent& event) override
    {
        region.onRelease(event);
    }

    void onCancel(vn::graphics::Tool::CancelReason reason) override
    {
        region.onCancel(reason);
    }

    void onHoverLeave() override
    {
        region.onHoverLeave();
    }

  public:
    RecordingViewRegion region;
    int                 attaches = 0;
    int                 detaches = 0;
};

} // namespace

TEST(ViewOrientationTest, TheFactoryNormalizesAndRefusesDegeneratePairs)
{
    const auto valid = vn::graphics::ViewOrientation::from(Vec3d(0.0, 0.0, 2.0), Vec3d(0.0, 3.0, 1.0));
    ASSERT_TRUE(valid.has_value());
    EXPECT_TRUE(valid->isValid());
    EXPECT_NEAR(valid->eye_direction.x, 0.0, 1.0e-12);
    EXPECT_NEAR(valid->eye_direction.y, 0.0, 1.0e-12);
    EXPECT_NEAR(valid->eye_direction.z, 1.0, 1.0e-12);
    EXPECT_NEAR(valid->up.x, 0.0, 1.0e-12);
    EXPECT_NEAR(valid->up.y, 1.0, 1.0e-12);
    EXPECT_NEAR(valid->up.z, 0.0, 1.0e-12);

    EXPECT_FALSE(vn::graphics::ViewOrientation::from(Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0)).has_value());
    EXPECT_FALSE(vn::graphics::ViewOrientation::from(Vec3d(0.0, 0.0, 1.0), Vec3d(0.0, 0.0, -2.0)).has_value());
    EXPECT_FALSE(vn::graphics::ViewOrientation::from(Vec3d(0.0, 0.0, 1.0), Vec3d(0.0, 0.0, 0.0)).has_value());
    EXPECT_TRUE(vn::graphics::ViewOrientation::from(Vec3d(0.0, 0.0, 1.0), Vec3d(0.0, 1.0, 0.0)).has_value()) << "a perpendicular up is legal";
    EXPECT_FALSE(vn::graphics::ViewOrientation{}.isValid());
}

TEST(ViewCubeTest, TheCellTableCoversSixFacesTwelveEdgesAndEightCorners)
{
    const auto cells = vn::graphics::viewCubeCells();
    ASSERT_EQ(cells.size(), vn::graphics::kViewCubeCellCount);

    int                faces   = 0;
    int                edges   = 0;
    int                corners = 0;
    std::vector<Vec3d> directions;
    for (const auto& cell : cells) {
        ASSERT_TRUE(cell.isValid());
        switch (cell.featureCount()) {
        case 1: ++faces; break;
        case 2: ++edges; break;
        case 3: ++corners; break;
        default: FAIL() << "unexpected feature count";
        }
        const auto orientation = vn::graphics::viewCubeOrientation(cell);
        ASSERT_TRUE(orientation.has_value());
        EXPECT_TRUE(orientation->isValid());
        EXPECT_NEAR(orientation->eye_direction.dot(orientation->up), 0.0, 1.0e-9);
        directions.push_back(orientation->eye_direction);
    }
    EXPECT_EQ(faces, 6);
    EXPECT_EQ(edges, 12);
    EXPECT_EQ(corners, 8);
    for (std::size_t i = 0; i < directions.size(); ++i) {
        for (std::size_t j = i + 1; j < directions.size(); ++j) {
            EXPECT_LT(directions[i].dot(directions[j]), 0.999999) << "each cell must name a distinct direction";
        }
    }

    const auto top = vn::graphics::viewCubeOrientation(vn::graphics::ViewCubeCell{ 0, 0, 1 });
    ASSERT_TRUE(top.has_value());
    EXPECT_NEAR(top->eye_direction.z, 1.0, 1.0e-12);
    EXPECT_NEAR(top->up.x, 0.0, 1.0e-12);
    EXPECT_NEAR(top->up.y, 1.0, 1.0e-12);
    EXPECT_NEAR(top->up.z, 0.0, 1.0e-12);

    const auto bottom = vn::graphics::viewCubeOrientation(vn::graphics::ViewCubeCell{ 0, 0, -1 });
    ASSERT_TRUE(bottom.has_value());
    EXPECT_NEAR(bottom->eye_direction.z, -1.0, 1.0e-12);
    EXPECT_NEAR(bottom->up.y, 1.0, 1.0e-12);

    const auto right = vn::graphics::viewCubeOrientation(vn::graphics::ViewCubeCell{ 1, 0, 0 });
    ASSERT_TRUE(right.has_value());
    EXPECT_NEAR(right->eye_direction.x, 1.0, 1.0e-12);
    EXPECT_NEAR(right->up.z, 1.0, 1.0e-12);

    EXPECT_FALSE(vn::graphics::viewCubeOrientation(vn::graphics::ViewCubeCell{ 0, 0, 0 }).has_value());
    EXPECT_FALSE(vn::graphics::viewCubeOrientation(vn::graphics::ViewCubeCell{ 2, 0, 0 }).has_value());
}

TEST(OrbitCameraManipulatorTest, OrientToPreservesCentreDistanceAndProjection)
{
    auto camera = vn::make_shared<vn::graphics::Camera>();
    camera->lookAt(Vec3d(3.0, 4.0, 5.0), Vec3d(1.0, -2.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    camera->setPerspective(40.0, 0.1, 100.0);
    const auto                           initial_fov = camera->fieldOfView();
    vn::graphics::OrbitCameraManipulator manipulator(camera.get());
    const Vec3d                          center   = manipulator.orbitCenter();
    const double                         distance = manipulator.orbitDistance();

    const auto target = vn::graphics::ViewOrientation::from(Vec3d(1.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    ASSERT_TRUE(target.has_value());
    ASSERT_TRUE(manipulator.orientTo(*target));

    EXPECT_EQ(camera->projectionType(), vn::graphics::Camera::ProjectionType::Perspective);
    EXPECT_EQ(camera->fieldOfView(), initial_fov);
    EXPECT_NEAR(manipulator.orbitCenter().x, center.x, 1.0e-12);
    EXPECT_NEAR(manipulator.orbitCenter().y, center.y, 1.0e-12);
    EXPECT_NEAR(manipulator.orbitCenter().z, center.z, 1.0e-12);
    EXPECT_NEAR(manipulator.orbitDistance(), distance, 1.0e-12);
    EXPECT_NEAR(camera->eye().x, center.x + distance, 1.0e-9);
    EXPECT_NEAR(camera->eye().y, center.y, 1.0e-9);
    EXPECT_NEAR(camera->eye().z, center.z, 1.0e-9);
    EXPECT_NEAR(camera->target().x, center.x, 1.0e-9);
    EXPECT_NEAR(camera->up().z, 1.0, 1.0e-9);

    // An invalid orientation is refused whole and leaves the camera where it was.
    const Vec3d eye_before = camera->eye();
    const Vec3d up_before  = camera->up();
    EXPECT_FALSE(manipulator.orientTo(vn::graphics::ViewOrientation{}));
    EXPECT_EQ(camera->eye(), eye_before);
    EXPECT_EQ(camera->up(), up_before);
}

TEST(OrbitCameraManipulatorTest, OrientToHandlesPolesRollAndOrthographicWindows)
{
    // A rolled view (up rotated about the view axis) is levelled by a canonical cube target.
    auto camera = vn::make_shared<vn::graphics::Camera>();
    camera->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(1.0, 0.0, 0.0));
    vn::graphics::OrbitCameraManipulator manipulator(camera.get());
    const auto                           right = vn::graphics::ViewOrientation::from(Vec3d(1.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    ASSERT_TRUE(right.has_value());
    ASSERT_TRUE(manipulator.orientTo(*right));
    EXPECT_NEAR(camera->up().x, 0.0, 1.0e-9);
    EXPECT_NEAR(camera->up().y, 0.0, 1.0e-9);
    EXPECT_NEAR(camera->up().z, 1.0, 1.0e-9);

    // Top and bottom views keep the canonical up (the pole azimuth is read from up, not forced to yaw 0).
    const auto top = vn::graphics::ViewOrientation::from(Vec3d(0.0, 0.0, 1.0), Vec3d(0.0, 1.0, 0.0));
    ASSERT_TRUE(top.has_value());
    ASSERT_TRUE(manipulator.orientTo(*top));
    EXPECT_NEAR(camera->up().x, 0.0, 1.0e-9);
    EXPECT_NEAR(camera->up().y, 1.0, 1.0e-9);
    EXPECT_NEAR(camera->up().z, 0.0, 1.0e-9);

    const auto bottom = vn::graphics::ViewOrientation::from(Vec3d(0.0, 0.0, -1.0), Vec3d(0.0, 1.0, 0.0));
    ASSERT_TRUE(bottom.has_value());
    ASSERT_TRUE(manipulator.orientTo(*bottom));
    EXPECT_NEAR(camera->up().y, 1.0, 1.0e-9);

    // An arbitrary rolled target is applied exactly: eye direction and up both land on the requested vectors.
    const auto tilted = vn::graphics::ViewOrientation::from(Vec3d(1.0, 1.0, 0.5), Vec3d(-0.2, 0.4, 0.9));
    ASSERT_TRUE(tilted.has_value());
    ASSERT_TRUE(manipulator.orientTo(*tilted));
    const Vec3d eye_offset = camera->eye() - manipulator.orbitCenter();
    const Vec3d eye_dir    = eye_offset.normalized();
    EXPECT_NEAR(eye_dir.x, tilted->eye_direction.x, 1.0e-9);
    EXPECT_NEAR(eye_dir.y, tilted->eye_direction.y, 1.0e-9);
    EXPECT_NEAR(eye_dir.z, tilted->eye_direction.z, 1.0e-9);
    EXPECT_NEAR(camera->up().x, tilted->up.x, 1.0e-9);
    EXPECT_NEAR(camera->up().y, tilted->up.y, 1.0e-9);
    EXPECT_NEAR(camera->up().z, tilted->up.z, 1.0e-9);

    // Mode does not change the command's meaning: an explicit orientation command is a turntable result.
    manipulator.setMode(vn::graphics::CameraManipulator::Mode::FirstPerson);
    const Vec3d  center_before   = manipulator.orbitCenter();
    const double distance_before = manipulator.orbitDistance();
    ASSERT_TRUE(manipulator.orientTo(*right));
    EXPECT_NEAR(manipulator.orbitCenter().x, center_before.x, 1.0e-12);
    EXPECT_NEAR(manipulator.orbitDistance(), distance_before, 1.0e-12);

    // An orthographic window survives an orientation change verbatim.
    auto ortho = vn::make_shared<vn::graphics::Camera>();
    ortho->lookAt(Vec3d(3.0, 4.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    ortho->setOrthographic(-7.0, 11.0, -5.0, 9.0, 0.25, 500.0);
    const auto                           window_before = ortho->orthographicWindow();
    vn::graphics::OrbitCameraManipulator ortho_manipulator(ortho.get());
    ASSERT_TRUE(ortho_manipulator.orientTo(*right));
    const auto window_after = ortho->orthographicWindow();
    ASSERT_TRUE(window_before.has_value());
    ASSERT_TRUE(window_after.has_value());
    EXPECT_DOUBLE_EQ(window_after->left, window_before->left);
    EXPECT_DOUBLE_EQ(window_after->right, window_before->right);
    EXPECT_DOUBLE_EQ(window_after->bottom, window_before->bottom);
    EXPECT_DOUBLE_EQ(window_after->top, window_before->top);
}

TEST(ViewCubeTest, FramingCameraIsAParallelProjectionThatContainsEveryCubeOrientation)
{
    auto cube = vn::make_shared<vn::graphics::ViewCube>();
    EXPECT_EQ(cube->camera()->projectionType(), vn::graphics::Camera::ProjectionType::Orthographic);
    EXPECT_FALSE(cube->camera()->fieldOfView().has_value()) << "a parallel projection has no perspective field of view";
    const auto window = cube->camera()->orthographicWindow();
    ASSERT_TRUE(window.has_value());
    EXPECT_DOUBLE_EQ(window->width(), window->height());
    EXPECT_GT(window->width() * 0.5, std::sqrt(3.0)) << "the square window contains the unit cube at every orientation";
    EXPECT_LE(window->left, -1.0) << "the cube stays inside the parallel window";
    EXPECT_LE(window->bottom, -1.0);
    EXPECT_GE(window->right, 1.0);
    EXPECT_GE(window->top, 1.0);
}

TEST(ViewCubeTest, FrameMirrorKeepsSourceForwardAndRollOnTheFramingCamera)
{
    auto cube   = vn::make_shared<vn::graphics::ViewCube>();
    auto source = vn::make_shared<vn::graphics::Camera>();
    // Looking from +X toward the origin with a rolled up vector in the YZ plane.
    source->lookAt(Vec3d(3.0, 0.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.6, 0.8));
    cube->setSourceCamera(source);
    cube->onFrame(vn::graphics::FrameContext{});

    const Vec3d forward = (cube->camera()->target() - cube->camera()->eye()).normalized();
    EXPECT_NEAR(forward.x, -1.0, 1.0e-9);
    EXPECT_NEAR(forward.y, 0.0, 1.0e-9);
    EXPECT_NEAR(forward.z, 0.0, 1.0e-9);
    EXPECT_NEAR(cube->camera()->up().x, 0.0, 1.0e-9);
    EXPECT_NEAR(cube->camera()->up().y, 0.6, 1.0e-9);
    EXPECT_NEAR(cube->camera()->up().z, 0.8, 1.0e-9);
    EXPECT_EQ(cube->camera()->projectionType(), vn::graphics::Camera::ProjectionType::Orthographic);
    const auto window_before = cube->camera()->orthographicWindow();
    ASSERT_TRUE(window_before.has_value());

    // Changing the source camera's roll shows up on the next frame, not on the main camera.
    source->lookAt(Vec3d(3.0, 0.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, -0.8, 0.6));
    cube->onFrame(vn::graphics::FrameContext{});
    EXPECT_NEAR(cube->camera()->up().y, -0.8, 1.0e-9);
    EXPECT_NEAR(cube->camera()->up().z, 0.6, 1.0e-9);
    const auto window_after = cube->camera()->orthographicWindow();
    ASSERT_TRUE(window_after.has_value());
    EXPECT_DOUBLE_EQ(window_after->width(), window_before->width()) << "mirroring preserves the cube's parallel window size";
    EXPECT_DOUBLE_EQ(window_after->height(), window_before->height());
    const Vec3d forward_after = (cube->camera()->target() - cube->camera()->eye()).normalized();
    const Vec3d right_after   = forward_after.cross(cube->camera()->up()).normalized();
    const Vec3d up_after      = right_after.cross(forward_after).normalized();
    const double expect_right = std::abs(right_after.x) + std::abs(right_after.y) + std::abs(right_after.z);
    const double expect_top   = std::abs(up_after.x) + std::abs(up_after.y) + std::abs(up_after.z);
    EXPECT_DOUBLE_EQ(window_after->right, expect_right) << "the silhouette stays anchored against the window's top-right edges";
    EXPECT_DOUBLE_EQ(window_after->top, expect_top);
}

TEST(ViewCubeTest, BoxAnchorsTopRightAndHidesWhenTheAreaIsTooSmall)
{
    auto cube = vn::make_shared<vn::graphics::ViewCube>();
    cube->onSurfaceResized(800, 500);
    const auto box = cube->boxViewport();
    EXPECT_EQ(box.width, vn::graphics::kViewCubeBoxSize);
    EXPECT_EQ(box.height, vn::graphics::kViewCubeBoxSize);
    EXPECT_EQ(box.x, 800 - 16 - vn::graphics::kViewCubeBoxSize);
    EXPECT_EQ(box.y, 16);

    cube->onSurfaceResized(100, 30);
    EXPECT_EQ(cube->boxViewport().width, 0);
    EXPECT_EQ(cube->boxViewport().height, 0);
    cube->onSurfaceResized(100, 200);
    EXPECT_EQ(cube->boxViewport().width, 68);
    EXPECT_EQ(cube->boxViewport().height, 68);
    EXPECT_EQ(cube->boxViewport().x, 16);
    EXPECT_EQ(cube->boxViewport().y, 16);
    cube->onSurfaceResized(0, 200);
    EXPECT_EQ(cube->boxViewport().width, 0);
}

TEST(ViewCubeTest, HitTestMapsTheVisibleFaceEdgeAndCornerToOneCell)
{
    auto cube = vn::make_shared<vn::graphics::ViewCube>();
    cube->setSourceCamera(topViewSource());
    cube->setBoxSize(vn::graphics::kViewCubeBoxSize);
    cube->onSurfaceResized(400, 300);
    cube->onFrame(vn::graphics::FrameContext{});
    ASSERT_TRUE(cube->camera()->orthographicWindow().has_value());

    // Top view through the orthographic framing camera; world points map directly into the device-pixel box.
    const auto centre_point = topViewPoint(*cube, 0.0, 0.0);
    const auto centre       = cube->cellAt(centre_point.first, centre_point.second);
    ASSERT_TRUE(centre.has_value());
    EXPECT_EQ(*centre, (vn::graphics::ViewCubeCell{ 0, 0, 1 }));

    // Inside the central face block -> the +Z face.
    const auto face_point = topViewPoint(*cube, 0.5, 0.5);
    const auto face       = cube->cellAt(face_point.first, face_point.second);
    ASSERT_TRUE(face.has_value());
    EXPECT_EQ(*face, (vn::graphics::ViewCubeCell{ 0, 0, 1 }));

    // In the right edge strip -> the +X/+Z edge.
    const auto edge_point = topViewPoint(*cube, 0.9, 0.0);
    const auto edge       = cube->cellAt(edge_point.first, edge_point.second);
    ASSERT_TRUE(edge.has_value());
    EXPECT_EQ(*edge, (vn::graphics::ViewCubeCell{ 1, 0, 1 }));

    // In the upper-right corner block -> the +X/+Y/+Z corner.
    const auto corner_point = topViewPoint(*cube, 0.9, 0.9);
    const auto corner       = cube->cellAt(corner_point.first, corner_point.second);
    ASSERT_TRUE(corner.has_value());
    EXPECT_EQ(*corner, (vn::graphics::ViewCubeCell{ 1, 1, 1 }));

    // Outside the box, or in the box corner where no cube ray hits -> no cell.
    const auto box = cube->boxViewport();
    EXPECT_FALSE(cube->cellAt(0.0, 0.0).has_value());
    EXPECT_FALSE(cube->cellAt(static_cast<double>(box.x) + 2.0, static_cast<double>(box.y) + 2.0).has_value());
    EXPECT_TRUE(cube->contains(face_point.first, face_point.second));
    EXPECT_FALSE(cube->contains(0.0, 0.0));

    // Hover highlight is the same cell the hit test reports; leaving clears every patch.
    cube->onMove(moveTo(face_point.first, face_point.second));
    EXPECT_EQ(cube->hoveredCell(), face);
    const auto* root = dynamic_cast<const vn::graphics::Group*>(cube->content()->root().get());
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(root->children().size(), 1u + vn::graphics::kViewCubeCellCount);
    const auto* body = dynamic_cast<const vn::graphics::Group*>(root->children().front().get());
    ASSERT_NE(body, nullptr);
    ASSERT_EQ(body->children().size(), 6u + 36u) << "six face geometries and thirty-six cube-edge segments";
    std::size_t total_positions = 0;
    std::size_t visible_faces   = 0;
    std::size_t visible_edges   = 0;
    for (std::size_t index = 0; index < body->children().size(); ++index) {
        const auto* part = dynamic_cast<const vn::graphics::Geometry*>(body->children()[index].get());
        ASSERT_NE(part, nullptr);
        EXPECT_TRUE(part->hasBuffer(vn::graphics::Geometry::kColorLocation)) << "every face/edge component carries vertex colours";
        EXPECT_GT(part->colorCount(), 0u);
        total_positions += part->positionCount();
        if (part->isVisible()) {
            (index < 6u ? visible_faces : visible_edges)++;
        }
    }
    EXPECT_EQ(visible_faces, 1u) << "a face-on view shows only the facing shaded face";
    EXPECT_EQ(visible_edges, 12u) << "four visible perimeter edges, three segments each; back edges are withdrawn";
    EXPECT_GT(total_positions, 6u * 8u * 4u) << "every face carries its fill and axis-letter strokes";
    int visible_patches = 0;
    for (std::size_t i = 1; i < root->children().size(); ++i) {
        if (root->children()[i]->isVisible()) {
            ++visible_patches;
        }
    }
    EXPECT_EQ(visible_patches, 1);
    cube->onHoverLeave();
    EXPECT_FALSE(cube->hoveredCell().has_value());
    visible_patches = 0;
    for (std::size_t i = 1; i < root->children().size(); ++i) {
        if (root->children()[i]->isVisible()) {
            ++visible_patches;
        }
    }
    EXPECT_EQ(visible_patches, 0);
}

TEST(ViewCubeTest, BodyHidesBackFacesAndCullsHiddenCubeEdgeSegmentsFromEveryView)
{
    auto cube   = vn::make_shared<vn::graphics::ViewCube>();
    auto source = vn::make_shared<vn::graphics::Camera>();
    cube->setSourceCamera(source);

    const auto count_visible = [&]() {
        const auto* root = dynamic_cast<const vn::graphics::Group*>(cube->content()->root().get());
        if (root == nullptr || root->children().empty()) {
            return std::pair<std::size_t, std::size_t>{ 0u, 0u };
        }
        const auto* body = dynamic_cast<const vn::graphics::Group*>(root->children().front().get());
        if (body == nullptr || body->children().size() != 6u + 36u) {
            return std::pair<std::size_t, std::size_t>{ 0u, 0u };
        }
        std::size_t faces = 0;
        std::size_t edges = 0;
        for (std::size_t index = 0; index < body->children().size(); ++index) {
            if (body->children()[index]->isVisible()) {
                (index < 6u ? faces : edges)++;
            }
        }
        return std::pair<std::size_t, std::size_t>{ faces, edges };
    };

    // Face-on: one face and its four perimeter edges (three segments each); the other faces and all back edges stay hidden.
    source->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    cube->onFrame(vn::graphics::FrameContext{});
    EXPECT_EQ(count_visible(), (std::pair<std::size_t, std::size_t>{ 1u, 12u }));

    // Corner-on: three visible faces and the nine edges touching at least one of them; the three far-corner edges
    // (each between two hidden faces) are the cube's hidden edges and must not be drawn.
    source->lookAt(Vec3d(1.0, 1.0, 1.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cube->onFrame(vn::graphics::FrameContext{});
    EXPECT_EQ(count_visible(), (std::pair<std::size_t, std::size_t>{ 3u, 27u }));

    // Edge-on: two visible faces meet on one edge and share seven visible edges.
    source->lookAt(Vec3d(1.0, 1.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cube->onFrame(vn::graphics::FrameContext{});
    EXPECT_EQ(count_visible(), (std::pair<std::size_t, std::size_t>{ 2u, 21u }));
}

TEST(ViewCubeTest, HoverHidesCubeEdgeSegmentsInsideTheBlockAndOutlinesItsOuterBoundary)
{
    auto cube = vn::make_shared<vn::graphics::ViewCube>();
    cube->setSourceCamera(topViewSource());
    cube->onSurfaceResized(400, 300);
    cube->onFrame(vn::graphics::FrameContext{});
    ASSERT_TRUE(cube->camera()->orthographicWindow().has_value());

    const auto* root = dynamic_cast<const vn::graphics::Group*>(cube->content()->root().get());
    ASSERT_NE(root, nullptr);
    const auto* body = dynamic_cast<const vn::graphics::Group*>(root->children().front().get());
    ASSERT_NE(body, nullptr);
    ASSERT_EQ(body->children().size(), 6u + 36u);

    const auto visible_segments = [&]() {
        std::size_t count = 0;
        for (std::size_t index = 6u; index < body->children().size(); ++index) {
            if (body->children()[index]->isVisible()) {
                ++count;
            }
        }
        return count;
    };
    const auto visible_highlights = [&]() {
        std::size_t count = 0;
        for (std::size_t index = 1u; index < root->children().size(); ++index) {
            if (root->children()[index]->isVisible()) {
                ++count;
            }
        }
        return count;
    };

    EXPECT_EQ(visible_segments(), 12u) << "default: twelve visible edge segments on the four perimeter edges";
    EXPECT_EQ(visible_highlights(), 0u);

    // Hovering a face cell highlights it but hides no cube-edge segment.
    const auto face_point = topViewPoint(*cube, 0.0, 0.0);
    cube->onMove(moveTo(face_point.first, face_point.second));
    EXPECT_EQ(cube->hoveredCell(), (vn::graphics::ViewCubeCell{ 0, 0, 1 }));
    EXPECT_EQ(visible_segments(), 12u);
    EXPECT_EQ(visible_highlights(), 1u);

    // Hovering an edge cell hides the middle segment of the matching cube edge.
    const auto edge_point = topViewPoint(*cube, 0.9, 0.0);
    cube->onMove(moveTo(edge_point.first, edge_point.second));
    EXPECT_EQ(cube->hoveredCell(), (vn::graphics::ViewCubeCell{ 1, 0, 1 }));
    EXPECT_EQ(visible_segments(), 11u);
    EXPECT_EQ(visible_highlights(), 1u);

    // Hovering a corner cell hides the two visible corner segments meeting there (the third edge is already hidden
    // because both its adjacent faces are back-facing in this top view).
    const auto corner_point = topViewPoint(*cube, 0.9, 0.9);
    cube->onMove(moveTo(corner_point.first, corner_point.second));
    EXPECT_EQ(cube->hoveredCell(), (vn::graphics::ViewCubeCell{ 1, 1, 1 }));
    EXPECT_EQ(visible_segments(), 10u);
    EXPECT_EQ(visible_highlights(), 1u);

    // Leaving restores every edge segment and hides the block highlight.
    cube->onHoverLeave();
    EXPECT_EQ(visible_segments(), 12u);
    EXPECT_EQ(visible_highlights(), 0u);
}

TEST(ViewCubeTest, HitTestUsesTheSameNormalizedBoxAtAHigherPixelRatio)
{
    auto cube = vn::make_shared<vn::graphics::ViewCube>();
    cube->setSourceCamera(topViewSource());
    cube->setPixelRatio(1.5);
    cube->onSurfaceResized(400, 300);
    cube->onFrame(vn::graphics::FrameContext{});

    const auto box = cube->boxViewport();
    const int  side_at_ratio = vn::graphics::kViewCubeBoxSize * 3 / 2;
    EXPECT_EQ(box.width, side_at_ratio) << "the logical box side keeps its apparent size at 1.5 DPR";
    EXPECT_EQ(box.height, side_at_ratio);
    EXPECT_EQ(box.x, 600 - 24 - side_at_ratio) << "the margin is a logical length too";
    EXPECT_EQ(box.y, 24);
    const auto window = cube->camera()->orthographicWindow();
    ASSERT_TRUE(window.has_value());
    const double centre_x = (static_cast<double>(box.x) + (0.0 - window->left) / window->width() * box.width) / 1.5;
    const double centre_y = (static_cast<double>(box.y) + (window->top - 0.0) / window->height() * box.height) / 1.5;
    const auto   centre   = cube->cellAt(centre_x, centre_y);
    ASSERT_TRUE(centre.has_value());
    EXPECT_EQ(*centre, (vn::graphics::ViewCubeCell{ 0, 0, 1 }));
    EXPECT_FALSE(cube->cellAt(centre_x + 60.0, centre_y).has_value());
}

TEST(ViewCubeTest, ClickSubmitsTheReleaseCellAndPressDoesNotApplyAnything)
{
    auto cube = vn::make_shared<vn::graphics::ViewCube>();
    cube->setSourceCamera(topViewSource());
    cube->onSurfaceResized(400, 300);
    cube->onFrame(vn::graphics::FrameContext{});
    RecordingViewNavigation navigation;
    cube->onAttach(navigation);
    ASSERT_TRUE(cube->camera()->orthographicWindow().has_value());
    const auto centre_point = topViewPoint(*cube, 0.0, 0.0);
    const auto edge_point   = topViewPoint(*cube, 0.9, 0.0);

    EXPECT_EQ(cube->onPress(pressAt(centre_point.first, centre_point.second)), vn::graphics::Tool::Claim::OnRelease);
    EXPECT_TRUE(navigation.orientations.empty()) << "press never changes the view";
    EXPECT_EQ(cube->onPress(pressAt(centre_point.first, centre_point.second, MouseButton::Right)), vn::graphics::Tool::Claim::None);

    cube->onMove(moveTo(edge_point.first, edge_point.second));
    ASSERT_TRUE(cube->hoveredCell().has_value());
    EXPECT_EQ(*cube->hoveredCell(), (vn::graphics::ViewCubeCell{ 1, 0, 1 }));
    cube->onRelease(releaseAt(edge_point.first, edge_point.second));
    ASSERT_EQ(navigation.orientations.size(), 1u);
    const auto expected = vn::graphics::viewCubeOrientation(vn::graphics::ViewCubeCell{ 1, 0, 1 });
    ASSERT_TRUE(expected.has_value());
    EXPECT_EQ(navigation.orientations.front(), *expected);
    EXPECT_FALSE(cube->hoveredCell().has_value());

    // Cancellation clears hover without committing.
    cube->onMove(moveTo(centre_point.first, centre_point.second));
    ASSERT_TRUE(cube->hoveredCell().has_value());
    cube->onCancel(vn::graphics::Tool::CancelReason::Escape);
    EXPECT_FALSE(cube->hoveredCell().has_value());
    EXPECT_EQ(navigation.orientations.size(), 1u);
    cube->onDetach();
}

TEST(InputRouterViewRegionTest, HoverAndPressInsideTheRegionNeverReachTheToolOrNavigation)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool;
    NullToolContext           tool_context;
    RecordingViewRegion       control;
    vn::graphics::InputRouter router(&manipulator);
    ASSERT_TRUE(router.activateTool(&tool, &tool_context));

    router.pushEvent(moveTo(150.0, 50.0), &control);
    ASSERT_EQ(control.moves.size(), 1u);
    EXPECT_TRUE(tool.moves.empty()) << "the active tool does not see hover over view chrome";
    EXPECT_TRUE(manipulator.moves.empty());

    router.pushEvent(pressAt(150.0, 50.0), &control);
    ASSERT_EQ(control.presses.size(), 1u);
    EXPECT_EQ(control.leaves, 1) << "a button going down ends hover";
    EXPECT_TRUE(tool.presses.empty());
    EXPECT_TRUE(manipulator.presses.empty());
    router.pushEvent(releaseAt(150.0, 50.0), &control);
    ASSERT_EQ(control.releases.size(), 1u);
    EXPECT_TRUE(tool.releases.empty());
    EXPECT_TRUE(manipulator.presses.empty());

    // Re-entering establishes hover again; leaving clears hover once and gives the next hover back to the active tool.
    router.pushEvent(moveTo(150.0, 50.0), &control);
    ASSERT_EQ(control.moves.size(), 2u);
    router.pushEvent(moveTo(50.0, 50.0), &control);
    EXPECT_EQ(control.leaves, 2);
    ASSERT_EQ(tool.moves.size(), 1u);

    // Press outside is the active tool's, exactly as before.
    router.pushEvent(pressAt(50.0, 50.0), &control);
    ASSERT_EQ(tool.presses.size(), 1u);
    EXPECT_EQ(control.presses.size(), 1u);
    router.pushEvent(releaseAt(50.0, 50.0), &control);
    ASSERT_EQ(tool.releases.size(), 1u);
}

TEST(InputRouterViewRegionTest, ADragFromTheRegionBecomesNavigationNotTheTool)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool;
    NullToolContext           tool_context;
    RecordingViewRegion       control;
    vn::graphics::InputRouter router(&manipulator);
    ASSERT_TRUE(router.activateTool(&tool, &tool_context));

    router.pushEvent(pressAt(150.0, 50.0), &control);
    router.pushEvent(moveTo(260.0, 50.0), &control); // well beyond the click slop

    ASSERT_EQ(control.cancels.size(), 1u);
    EXPECT_EQ(control.cancels.front(), vn::graphics::Tool::CancelReason::Abandoned);
    EXPECT_TRUE(control.releases.empty());
    EXPECT_TRUE(tool.presses.empty());
    EXPECT_TRUE(tool.moves.empty());
    ASSERT_EQ(manipulator.presses.size(), 1u);
    EXPECT_DOUBLE_EQ(manipulator.presses.front().first, 150.0);
    ASSERT_EQ(manipulator.moves.size(), 1u);
    EXPECT_DOUBLE_EQ(manipulator.moves.front().first, 260.0);

    router.pushEvent(moveTo(300.0, 50.0), &control);
    router.pushEvent(releaseAt(300.0, 50.0), &control);
    EXPECT_TRUE(tool.releases.empty());
    EXPECT_EQ(manipulator.releases.size(), 1u);
}

TEST(InputRouterViewRegionTest, WithdrawingRegionClearsHoverAndCancelsItsGesture)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool;
    NullToolContext           tool_context;
    RecordingViewRegion       control;
    vn::graphics::InputRouter router(&manipulator);
    ASSERT_TRUE(router.activateTool(&tool, &tool_context));

    router.pushEvent(moveTo(150.0, 50.0), &control);
    ASSERT_EQ(control.moves.size(), 1u);
    router.withdrawRegion(&control);
    EXPECT_EQ(control.leaves, 1);
    router.pushEvent(moveTo(150.0, 50.0), nullptr);
    ASSERT_EQ(tool.moves.size(), 1u) << "with no chrome candidate, hover is the tool's as before";

    // Offer the chrome again, arm a click, then withdraw it: the gesture gets its Deactivated terminal, and its
    // release reaches nobody (the held button stays DOWN as nobody's).
    router.pushEvent(pressAt(150.0, 50.0), &control);
    ASSERT_TRUE(router.isRegionGestureRunning());
    router.withdrawRegion(&control);
    ASSERT_EQ(control.cancels.size(), 1u);
    EXPECT_EQ(control.cancels.back(), vn::graphics::Tool::CancelReason::Deactivated);
    EXPECT_FALSE(router.isRegionGestureRunning());
    router.pushEvent(releaseAt(150.0, 50.0), nullptr);
    EXPECT_TRUE(control.releases.empty()) << "the withdrawn chrome receives no release";
}

TEST(InputRouterViewRegionTest, CapturedRegionReceivesMovesAndRelease)
{
    RecordingManipulator      manipulator;
    RecordingTool             tool;
    NullToolContext           tool_context;
    RecordingViewRegion       region;
    vn::graphics::InputRouter router(&manipulator);
    region.capture_press = true;
    ASSERT_TRUE(router.activateTool(&tool, &tool_context));

    router.pushEvent(moveTo(150.0, 50.0), &region);
    ASSERT_EQ(region.moves.size(), 1u);
    router.pushEvent(pressAt(150.0, 50.0), &region);
    ASSERT_EQ(region.leaves, 1);
    ASSERT_TRUE(router.isRegionGestureRunning());
    router.pushEvent(moveTo(260.0, 50.0), &region);
    router.pushEvent(releaseAt(260.0, 50.0), &region);
    EXPECT_EQ(region.moves.size(), 2u);
    EXPECT_EQ(region.releases.size(), 1u);
    EXPECT_TRUE(region.cancels.empty());
    EXPECT_FALSE(router.isRegionGestureRunning());
    EXPECT_TRUE(tool.moves.empty());
    EXPECT_TRUE(tool.releases.empty());
    EXPECT_TRUE(manipulator.presses.empty());
}

TEST(ViewNavigationChromeSceneTest, SceneViewOwnsAttachmentAndChainReplacementWithdrawsChrome)
{
    auto                      view = vn::make_shared<vn::graphics::SceneView>();
    RecordingNavigationChrome chrome;
    view->resize(400, 300, 1.0);

    view->setNavigationChrome(&chrome);
    EXPECT_EQ(view->navigationChrome(), &chrome);
    EXPECT_TRUE(view->hasNavigationChrome());
    EXPECT_EQ(chrome.attaches, 1);
    EXPECT_EQ(chrome.detaches, 0);

    // SceneView offers the attached chrome's ViewInputRegion half as the transient candidate of its input events.
    view->pushEvent(moveTo(150.0, 50.0));
    EXPECT_EQ(chrome.region.moves.size(), 1u);

    // Replacing the chrome detaches the old one once and attaches the new one once.
    RecordingNavigationChrome replacement;
    view->setNavigationChrome(&replacement);
    EXPECT_EQ(view->navigationChrome(), &replacement);
    EXPECT_EQ(chrome.detaches, 1);
    EXPECT_EQ(replacement.attaches, 1);

    // Replacing the adopted chain withdraws the chrome while it is still attached, once.
    auto engine = vn::make_shared<vn::graphics::RenderEngine>();
    view->setEngine(engine);
    vn::graphics::BuiltinPipelineDesc desc;
    desc.camera  = view->camera();
    desc.content = view->scene();
    auto chain   = vn::graphics::BuiltinPipeline::build(engine, desc, view.get());
    ASSERT_NE(chain, nullptr);
    view->setChain(chain);
    EXPECT_EQ(view->navigationChrome(), nullptr);
    EXPECT_FALSE(view->hasNavigationChrome());
    EXPECT_EQ(replacement.detaches, 1);
    EXPECT_EQ(chrome.detaches, 1);

    // A chrome the view no longer holds is not offered after a chain replacement.
    view->pushEvent(moveTo(150.0, 50.0));
    EXPECT_EQ(chrome.region.moves.size(), 1u);
    EXPECT_EQ(replacement.region.moves.size(), 0u);
}

TEST(ViewCubeSceneTest, ClickThroughSceneViewOrientsTheCurrentManipulator)
{
    auto view = vn::make_shared<vn::graphics::SceneView>();
    view->camera()->lookAt(Vec3d(2.0, 3.0, 6.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    view->resize(400, 300, 1.0);

    auto cube = vn::make_shared<vn::graphics::ViewCube>();
    cube->setSourceCamera(view->camera());
    cube->onSurfaceResized(400, 300);
    cube->onFrame(vn::graphics::FrameContext{});
    view->setNavigationChrome(cube.get());
    ASSERT_EQ(view->navigationChrome(), cube.get());
    EXPECT_TRUE(view->hasNavigationChrome());

    // The silhouette centre looks at the cube's +Z face from the diagonal source view; clicking it must orient the
    // view to the canonical top view (up +Y), not merely move the framing camera.
    const vn::graphics::Viewport box = cube->boxViewport();
    const auto                   window = cube->camera()->orthographicWindow();
    ASSERT_TRUE(window.has_value());
    const double centre_x = static_cast<double>(box.x) + (0.0 - window->left) / window->width() * box.width;
    const double centre_y = static_cast<double>(box.y) + (window->top - 0.0) / window->height() * box.height;
    view->pushEvent(pressAt(centre_x, centre_y));
    view->pushEvent(releaseAt(centre_x, centre_y));

    const auto camera = view->camera();
    EXPECT_NEAR(camera->eye().x, 0.0, 1.0e-9);
    EXPECT_NEAR(camera->eye().y, 0.0, 1.0e-9);
    EXPECT_NEAR(camera->eye().z, std::sqrt(49.0), 1.0e-9);
    EXPECT_NEAR(camera->up().x, 0.0, 1.0e-9);
    EXPECT_NEAR(camera->up().y, 1.0, 1.0e-9);
    EXPECT_NEAR(camera->up().z, 0.0, 1.0e-9);

    view->setNavigationChrome(nullptr);
    EXPECT_FALSE(view->hasNavigationChrome());
}

TEST(ViewCubePipelineTest, TheBuilderRegistersTheSuppliedCubeAsATerminalHudOverlay)
{
    auto engine = vn::make_shared<vn::graphics::RenderEngine>();
    auto view   = vn::make_shared<vn::graphics::SceneView>();
    view->setEngine(engine);
    view->resize(800, 500, 1.0);

    auto cube = vn::make_shared<vn::graphics::ViewCube>();
    cube->setSourceCamera(view->camera());

    vn::graphics::BuiltinPipelineDesc desc;
    desc.camera          = view->camera();
    desc.content         = view->scene();
    desc.view_cube.cube  = cube;
    desc.view_cube.order = 25;
    auto chain           = vn::graphics::BuiltinPipeline::build(engine, desc, view.get());
    ASSERT_NE(chain, nullptr);
    ASSERT_EQ(chain->overlayContent(vn::graphics::BuiltinPipeline::kViewCubeRole), cube.get());
    const auto pass = chain->pass(vn::graphics::BuiltinPipeline::kViewCubeRole);
    ASSERT_NE(pass, nullptr);
    EXPECT_EQ(pass->camera(), cube->camera().get());
    EXPECT_EQ(pass->content(), cube->content().get());
    EXPECT_TRUE(chain->isPassEnabled(vn::graphics::BuiltinPipeline::kViewCubeRole));

    view->setChain(chain);
    const auto box = cube->boxViewport();
    ASSERT_TRUE(pass->viewport().has_value());
    EXPECT_EQ(pass->viewport()->x, box.x);
    EXPECT_EQ(pass->viewport()->y, box.y);
    EXPECT_EQ(pass->viewport()->width, box.width);
    EXPECT_EQ(pass->viewport()->height, box.height);
    EXPECT_EQ(box.x, 800 - 16 - vn::graphics::kViewCubeBoxSize);
    EXPECT_EQ(box.y, 16);

    // A rebuilt chain re-registers the SAME cube instance; it does not mint a replacement.
    auto second = vn::graphics::BuiltinPipeline::build(engine, desc, view.get());
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(second->overlayContent(vn::graphics::BuiltinPipeline::kViewCubeRole), cube.get());
}
