#include "WalkCameraManipulator.hpp"

#include <vine/graphics/Camera.hpp>

#include <gamedemo/kit/Player.hpp>

namespace gamedemo
{

namespace
{

/// Radians of view rotation per pixel of left-button drag.
constexpr double kLookSensitivity = 0.0025;

/// Radians of view rotation per arrow-key press.
constexpr double kArrowLookStep = 0.07;

/// Distance to the camera target; only the direction matters for lookAt, so a fixed positive length is enough.
constexpr double kCameraTargetDistance = 10.0;

} // namespace

WalkCameraManipulator::WalkCameraManipulator(vn::rptr<vn::graphics::Camera> camera, kit::Player* player)
  : CameraManipulator(camera)
  , player_(player)
{}

void WalkCameraManipulator::apply()
{
    if (camera_ == nullptr || player_ == nullptr) {
        return;
    }
    const auto eye = player_->eye();
    camera_->lookAt(eye, eye + player_->forward() * kCameraTargetDistance, vn::math::Vec3d{ 0.0, 0.0, 1.0 });
}

void WalkCameraManipulator::onMousePress(const vn::windowing::MouseEvent& event)
{
    if (event.button == vn::windowing::MouseButton::Left) {
        looking_ = true;
        last_x_  = event.x;
        last_y_  = event.y;
    }
}

void WalkCameraManipulator::onMouseMove(const vn::windowing::MouseEvent& event)
{
    if (!looking_ || player_ == nullptr) {
        return;
    }
    const double dx = event.x - last_x_;
    const double dy = event.y - last_y_;
    last_x_         = event.x;
    last_y_         = event.y;
    // Dragging right turns the view right (yaw decreases), dragging up looks up (pitch increases).
    player_->look(-dx * kLookSensitivity, -dy * kLookSensitivity);
    apply();
}

void WalkCameraManipulator::onMouseRelease(const vn::windowing::MouseEvent& event)
{
    if (event.button == vn::windowing::MouseButton::Left) {
        looking_ = false;
    }
}

void WalkCameraManipulator::onScroll(const vn::windowing::ScrollEvent& event)
{
    (void)event;
}

void WalkCameraManipulator::onKeyDown(const vn::windowing::KeyEvent& event)
{
    if (player_ == nullptr) {
        return;
    }
    switch (event.code) {
    case vn::windowing::KeyCode::W: key_w_ = true; syncMoveInput(); break;
    case vn::windowing::KeyCode::S: key_s_ = true; syncMoveInput(); break;
    case vn::windowing::KeyCode::A: key_a_ = true; syncMoveInput(); break;
    case vn::windowing::KeyCode::D: key_d_ = true; syncMoveInput(); break;
    case vn::windowing::KeyCode::Space:
        if (!event.repeat) {
            player_->requestJump();
        }
        break;
    case vn::windowing::KeyCode::Left: player_->look(kArrowLookStep, 0.0); apply(); break;
    case vn::windowing::KeyCode::Right: player_->look(-kArrowLookStep, 0.0); apply(); break;
    case vn::windowing::KeyCode::Up: player_->look(0.0, kArrowLookStep); apply(); break;
    case vn::windowing::KeyCode::Down: player_->look(0.0, -kArrowLookStep); apply(); break;
    default: break;
    }
}

void WalkCameraManipulator::onKeyUp(const vn::windowing::KeyEvent& event)
{
    switch (event.code) {
    case vn::windowing::KeyCode::W: key_w_ = false; syncMoveInput(); break;
    case vn::windowing::KeyCode::S: key_s_ = false; syncMoveInput(); break;
    case vn::windowing::KeyCode::A: key_a_ = false; syncMoveInput(); break;
    case vn::windowing::KeyCode::D: key_d_ = false; syncMoveInput(); break;
    default: break;
    }
}

void WalkCameraManipulator::onResize(const vn::windowing::ResizeEvent& event)
{
    (void)event;
}

void WalkCameraManipulator::resetInput() noexcept
{
    looking_ = false;
    key_w_   = false;
    key_s_   = false;
    key_a_   = false;
    key_d_   = false;
    if (player_ != nullptr) {
        player_->clearInput();
    }
}

void WalkCameraManipulator::syncMoveInput() noexcept
{
    if (player_ == nullptr) {
        return;
    }
    const double forward = (key_w_ ? 1.0 : 0.0) - (key_s_ ? 1.0 : 0.0);
    const double right   = (key_d_ ? 1.0 : 0.0) - (key_a_ ? 1.0 : 0.0);
    player_->setMoveInput(forward, right);
}

} // namespace gamedemo
