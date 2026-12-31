#pragma once

#include "kit_global.hpp"

#include "Level.hpp"

namespace gamedemo::kit
{

/**
 * @brief First-person walking state: feet position, gaze, velocity and floor collision.
 *
 * @details
 * - The player is pure gameplay state and knows nothing about windows, cameras or rendering. The view feeds it
 *   movement axes and look deltas, advances it by a time step, and reads eye() / forward() to place its camera.
 * - Movement is continuous and frame-rate independent: setMoveInput() states the held direction, advance()
 *   accelerates towards the desired horizontal velocity, decelerates when input is released and resolves the step
 *   through Level::moveOnFloor().
 * - The player stays on the level floor at a fixed eye height. There is no jump, gravity or crouch by design.
 * - All methods are non-throwing; invalid non-positive time steps are ignored.
 */
class GAMEDEMO_KIT_API Player
{
  public:
    /**
     * @brief Creates a player at the level's spawn pose.
     *
     * @param level       Level the player walks on; it must outlive this player.
     * @param eye_height  Height of the eye above the feet in world units (default 1.7 m).
     * @param walk_speed  Maximum horizontal walking speed in world units per second (default 4.5 m/s).
     * @param radius      Radius of the circular collision footprint in world units (default 0.35 m).
     */
    Player(const Level& level, double eye_height = 1.7, double walk_speed = 4.5, double radius = 0.35);

  public:
    /**
     * @brief States the currently held movement axes.
     *
     * @details
     * - +1 forward is toward the horizontal gaze direction, +1 right is to the player's right; -1 reverses each.
     *   Diagonal input is normalised so walking diagonally is not faster than walking straight.
     * - Values are held until the next call; call clearInput() when focus is lost.
     *
     * @param forward Forward/backward axis, typically in [-1, 1].
     * @param right   Right/left axis, typically in [-1, 1].
     */
    void setMoveInput(double forward, double right) noexcept;

    /**
     * @brief Clears the held movement input without touching position or velocity.
     */
    void clearInput() noexcept;

    /**
     * @brief Turns the view about the eye by the given angle deltas.
     *
     * @details
     * - Positive @p delta_yaw turns left (counter-clockwise seen from +Z); positive @p delta_pitch looks up.
     * - Pitch is clamped to +/-85 degrees so the view never reaches a degenerate pole; yaw wraps to [-pi, pi].
     *
     * @param delta_yaw   Yaw change in radians.
     * @param delta_pitch Pitch change in radians.
     */
    void look(double delta_yaw, double delta_pitch) noexcept;

    /**
     * @brief Advances walking state by one frame interval.
     *
     * @details
     * - Non-positive @p delta_seconds is a no-op. Values above 0.1 s are clamped to 0.1 s so a stalled frame cannot
     *   teleport the player across the level.
     * - Velocity accelerates towards the desired velocity while input is held and decelerates to rest otherwise;
     *   the resulting displacement is resolved against the level's solid blocks, keeping the feet on the floor.
     *
     * @param delta_seconds Elapsed wall-clock time since the previous update in seconds.
     */
    void advance(double delta_seconds) noexcept;

    /**
     * @brief Restores the spawn position, spawn yaw and a level gaze, and stops all motion.
     */
    void resetToSpawn() noexcept;

  public:
    /**
     * @brief Returns the feet position on the level floor.
     *
     * @return World-space feet position; Z equals the level floor height.
     */
    Vec3d feet() const noexcept;

    /**
     * @brief Returns the eye position (feet plus eye height).
     *
     * @return World-space eye position.
     */
    Vec3d eye() const noexcept;

    /**
     * @brief Returns the unit gaze direction including pitch.
     *
     * @return Unit forward direction in world space.
     */
    Vec3d forward() const noexcept;

    /**
     * @brief Returns the unit horizontal right direction.
     *
     * @return Unit right direction in the XY plane.
     */
    Vec3d right() const noexcept;

    /**
     * @brief Returns the current yaw in radians.
     *
     * @return Yaw in [-pi, pi]; 0 looks along +X and pi/2 looks along +Y.
     */
    double yaw() const noexcept;

    /**
     * @brief Returns the current pitch in radians.
     *
     * @return Pitch in [-85 degrees, +85 degrees]; positive looks up.
     */
    double pitch() const noexcept;

    /**
     * @brief Returns the configured eye height above the feet.
     *
     * @return Eye height in world units.
     */
    double eyeHeight() const noexcept;

  private:
    const Level* level_{ nullptr };
    Vec3d        feet_{};
    Vec3d        velocity_{};
    double       yaw_{ 0.0 };
    double       pitch_{ 0.0 };
    double       eye_height_{ 1.7 };
    double       walk_speed_{ 4.5 };
    double       radius_{ 0.35 };
    double       forward_input_{ 0.0 };
    double       right_input_{ 0.0 };
};

} // namespace gamedemo::kit
