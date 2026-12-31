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

/// Downward acceleration applied while airborne, in world units per second squared.
constexpr double kGravity = 22.0;

/// Upward speed applied by a grounded jump request, in world units per second (peak height about 0.96 m).
constexpr double kJumpSpeed = 6.5;

/// Terminal fall speed, in world units per second, bounding the vertical substeps of one frame.
constexpr double kMaxFallSpeed = 30.0;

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
    return std::remainder(angle, 2.0 * vn::math::PI);
}

} // namespace

Player::Player(const Level& level, double eye_height, double walk_speed, double radius, double body_height)
  : level_(&level)
  , feet_(level.spawnFeet())
  , yaw_(level.spawnYaw())
  , eye_height_(eye_height)
  , body_height_(body_height)
  , walk_speed_(walk_speed)
  , radius_(radius)
  , grounded_(true)
{}

void Player::setMoveInput(double forward, double right) noexcept
{
    forward_input_ = std::clamp(forward, -1.0, 1.0);
    right_input_   = std::clamp(right, -1.0, 1.0);
}

void Player::clearInput() noexcept
{
    forward_input_  = 0.0;
    right_input_    = 0.0;
    jump_requested_ = false;
}

void Player::requestJump() noexcept
{
    jump_requested_ = true;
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
    change.z             = 0.0;
    const double change_length = std::sqrt(change.x * change.x + change.y * change.y);
    const double rate          = (wish_length > 1e-6 ? kAcceleration : kDeceleration) * dt;
    if (change_length > rate && change_length > 0.0) {
        change.x *= rate / change_length;
        change.y *= rate / change_length;
    }
    velocity_.x += change.x;
    velocity_.y += change.y;
    if (std::abs(velocity_.x) < 1e-6 && std::abs(velocity_.y) < 1e-6) {
        velocity_.x = 0.0;
        velocity_.y = 0.0;
    }

    // A jump request is consumed here: it only starts a jump from a grounded state and is dropped otherwise.
    const bool wants_jump = jump_requested_;
    jump_requested_       = false;
    if (wants_jump && grounded_) {
        velocity_.z = kJumpSpeed;
        grounded_   = false;
    }
    if (!grounded_) {
        velocity_.z = std::max(velocity_.z - kGravity * dt, -kMaxFallSpeed);
    }
    else {
        velocity_.z = 0.0;
    }

    const CharacterShape shape{ .radius = radius_, .height = body_height_, .step_height = 0.45 };
    const Vec3d          displacement{ velocity_.x * dt, velocity_.y * dt, velocity_.z * dt };
    const Vec3d          before = feet_;
    const CharacterMove  moved  = level_->moveCharacter(feet_, displacement, shape, grounded_);
    feet_                       = moved.position;

    // Horizontal velocity follows the resolved displacement, so a blocked direction loses its speed instead of
    // pushing forever against the wall (and sliding along it keeps only the tangential part).
    const double inv_dt = 1.0 / dt;
    velocity_.x         = (feet_.x - before.x) * inv_dt;
    velocity_.y         = (feet_.y - before.y) * inv_dt;
    const double speed  = std::sqrt(velocity_.x * velocity_.x + velocity_.y * velocity_.y);
    if (speed > walk_speed_ && speed > 0.0) {
        velocity_.x *= walk_speed_ / speed;
        velocity_.y *= walk_speed_ / speed;
    }

    if (moved.hit_ceiling) {
        velocity_.z = std::min(velocity_.z, 0.0);
    }
    if (moved.grounded) {
        velocity_.z = 0.0;
        grounded_   = true;
    }
    else {
        grounded_ = false;
    }
}

void Player::resetToSpawn() noexcept
{
    if (level_ == nullptr) {
        return;
    }
    feet_           = level_->spawnFeet();
    velocity_       = Vec3d{};
    yaw_            = level_->spawnYaw();
    pitch_          = 0.0;
    forward_input_  = 0.0;
    right_input_    = 0.0;
    grounded_       = true;
    jump_requested_ = false;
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

bool Player::isGrounded() const noexcept
{
    return grounded_;
}

} // namespace gamedemo::kit
