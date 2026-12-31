#include <gamedemo/kit/Player.hpp>

#include <algorithm>
#include <cmath>

#include <vine/math/Math.hpp>

namespace gamedemo::kit
{

namespace
{

/// Maximum simulated interval for one advance() call; longer stalls are clamped instead of teleporting the player.
constexpr double kMaxStepSeconds = 0.1;

/// Horizontal acceleration towards the desired velocity, in world units per second squared.
constexpr double kAcceleration = 30.0;

/// Horizontal deceleration when no movement input is held, in world units per second squared.
constexpr double kDeceleration = 24.0;

/// Pitch limit: 85 degrees keeps the view away from the degenerate world-up pole.
constexpr double kMaxPitchRadians = 85.0 * vn::math::DEG_TO_RAD;

/**
 * @brief Wraps an angle to [-pi, pi].
 *
 * @param angle Angle in radians.
 * @return Equivalent angle in [-pi, pi].
 */
double wrapAngle(double angle)
{
    const double wrapped = std::remainder(angle, 2.0 * vn::math::PI);
    return wrapped;
}

} // namespace

Player::Player(const Level& level, double eye_height, double walk_speed, double radius)
  : level_(&level)
  , feet_(level.spawnFeet())
  , yaw_(level.spawnYaw())
  , eye_height_(eye_height)
  , walk_speed_(walk_speed)
  , radius_(radius)
{}

void Player::setMoveInput(double forward, double right) noexcept
{
    forward_input_ = std::clamp(forward, -1.0, 1.0);
    right_input_   = std::clamp(right, -1.0, 1.0);
}

void Player::clearInput() noexcept
{
    forward_input_ = 0.0;
    right_input_   = 0.0;
}

void Player::look(double delta_yaw, double delta_pitch) noexcept
{
    if (std::isfinite(delta_yaw)) {
        yaw_ = wrapAngle(yaw_ + delta_yaw);
    }
    if (std::isfinite(delta_pitch)) {
        pitch_ = std::clamp(pitch_ + delta_pitch, -kMaxPitchRadians, kMaxPitchRadians);
    }
}

void Player::advance(double delta_seconds) noexcept
{
    if (!(delta_seconds > 0.0) || !std::isfinite(delta_seconds) || level_ == nullptr) {
        return;
    }
    const double dt = std::min(delta_seconds, kMaxStepSeconds);

    const Vec3d flat_forward{ std::cos(yaw_), std::sin(yaw_), 0.0 };
    const Vec3d flat_right{ std::sin(yaw_), -std::cos(yaw_), 0.0 };
    Vec3d       wish = flat_forward * forward_input_ + flat_right * right_input_;
    const double wish_length = std::sqrt(wish.x * wish.x + wish.y * wish.y);
    if (wish_length > 1.0) {
        wish.x /= wish_length;
        wish.y /= wish_length;
    }

    const Vec3d  desired = Vec3d{ wish.x * walk_speed_, wish.y * walk_speed_, 0.0 };
    Vec3d        change  = desired - velocity_;
    const double change_length = std::sqrt(change.x * change.x + change.y * change.y);
    const double rate          = (wish_length > 1e-6 ? kAcceleration : kDeceleration) * dt;
    if (change_length > rate && change_length > 0.0) {
        change.x *= rate / change_length;
        change.y *= rate / change_length;
    }
    velocity_.x += change.x;
    velocity_.y += change.y;
    velocity_.z = 0.0;
    if (std::abs(velocity_.x) < 1e-6 && std::abs(velocity_.y) < 1e-6) {
        velocity_ = Vec3d{};
    }

    feet_ = level_->moveOnFloor(feet_, Vec3d{ velocity_.x * dt, velocity_.y * dt, 0.0 }, radius_);
}

void Player::resetToSpawn() noexcept
{
    if (level_ == nullptr) {
        return;
    }
    feet_          = level_->spawnFeet();
    velocity_      = Vec3d{};
    yaw_           = level_->spawnYaw();
    pitch_         = 0.0;
    forward_input_ = 0.0;
    right_input_   = 0.0;
}

Vec3d Player::feet() const noexcept
{
    return feet_;
}

Vec3d Player::eye() const noexcept
{
    return Vec3d{ feet_.x, feet_.y, feet_.z + eye_height_ };
}

Vec3d Player::forward() const noexcept
{
    const double cos_pitch = std::cos(pitch_);
    return Vec3d{ cos_pitch * std::cos(yaw_), cos_pitch * std::sin(yaw_), std::sin(pitch_) };
}

Vec3d Player::right() const noexcept
{
    return Vec3d{ std::sin(yaw_), -std::cos(yaw_), 0.0 };
}

double Player::yaw() const noexcept
{
    return yaw_;
}

double Player::pitch() const noexcept
{
    return pitch_;
}

double Player::eyeHeight() const noexcept
{
    return eye_height_;
}

} // namespace gamedemo::kit
