#pragma once

#include <vine/Ptr.hpp>
#include <vine/graphics/CameraManipulator.hpp>
#include <vine/windowing/InputEvent.hpp>

namespace vn::graphics
{
class Camera;
} // namespace vn::graphics

namespace gamedemo::kit
{
class Player;
} // namespace gamedemo::kit

namespace gamedemo
{

/**
 * @brief Camera manipulator that turns window input into first-person walking.
 *
 * @details
 * - Movement is continuous: key presses only state which axes are held and `Player::advance()` integrates the motion
 *   once per frame. Space requests a jump. The left mouse button drag looks around; arrow keys also look in fixed
 *   steps.
 * - The manipulator is the single writer of the view camera: `apply()` copies the player's eye and gaze into the
 *   camera after every look change and after every frame update.
 * - It keeps no camera state of its own; the `kit::Player` owns the pose and the level collision.
 */
class WalkCameraManipulator final : public vn::graphics::CameraManipulator
{
  public:
    /**
     * @brief Creates a walking manipulator bound to a camera and a player state.
     *
     * @param camera Camera written by apply(); must outlive this manipulator.
     * @param player Player state read for the eye and gaze and fed by input; must outlive this manipulator.
     */
    WalkCameraManipulator(vn::rptr<vn::graphics::Camera> camera, kit::Player* player);

  public:
    /**
     * @brief Writes the player's current eye and gaze into the bound camera.
     */
    void apply() override;

    /**
     * @brief Starts a look drag on the left mouse button.
     *
     * @param event Mouse press event.
     */
    void onMousePress(const vn::windowing::MouseEvent& event) override;

    /**
     * @brief Applies a look delta while the left mouse button drag is active.
     *
     * @param event Mouse move event carrying the current pointer position.
     */
    void onMouseMove(const vn::windowing::MouseEvent& event) override;

    /**
     * @brief Ends the look drag on a left mouse release.
     *
     * @param event Mouse release event.
     */
    void onMouseRelease(const vn::windowing::MouseEvent& event) override;

    /**
     * @brief Ignores wheel input; the walking demo has no zoom gesture.
     *
     * @param event Scroll event.
     */
    void onScroll(const vn::windowing::ScrollEvent& event) override;

    /**
     * @brief Records a held movement key or applies an arrow-key look step.
     *
     * @param event Key press event.
     */
    void onKeyDown(const vn::windowing::KeyEvent& event) override;

    /**
     * @brief Releases a movement key.
     *
     * @param event Key release event.
     */
    void onKeyUp(const vn::windowing::KeyEvent& event) override;

    /**
     * @brief Stores the viewport size; walking does not depend on it yet.
     *
     * @param event Resize event.
     */
    void onResize(const vn::windowing::ResizeEvent& event) override;

  public:
    /**
     * @brief Releases every held key and the look drag, and clears the player's movement input.
     */
    void resetInput() noexcept;

  private:
    /// Pushes the held WASD keys into the player as movement axes.
    void syncMoveInput() noexcept;

    kit::Player* player_{ nullptr };
    bool         looking_{ false };
    double       last_x_{ 0.0 };
    double       last_y_{ 0.0 };
    bool         key_w_{ false };
    bool         key_s_{ false };
    bool         key_a_{ false };
    bool         key_d_{ false };
};

} // namespace gamedemo
