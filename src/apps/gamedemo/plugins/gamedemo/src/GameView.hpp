#pragma once

#include <memory>

#include <vine/Ptr.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/View3D.hpp>
#include <vine/graphics/FrameUpdate.hpp>

#include <gamedemo/kit/Level.hpp>
#include <gamedemo/kit/Player.hpp>

class QLabel;

namespace vn::graphics
{
class SceneView;
} // namespace vn::graphics

namespace vn::appfw::gui
{
class RenderControl;
} // namespace vn::appfw::gui

namespace gamedemo
{

class GameDocument;
class WalkCameraManipulator;

/**
 * @brief The demo's 3D view: one render control, the generated level scene and the first-person walker.
 *
 * @details
 * - Composition only: the view owns the render control and the player state, builds the scene once from the kit's
 *   level, installs the walking manipulator and registers itself as a frame update for continuous movement.
 * - It renders continuously while active (the game loop is a timer-driven frame request) and stops the timer when
 *   the view is deactivated. The engine's per-frame callback advances the player with the measured frame interval
 *   and writes the camera through the manipulator, the single viewpoint writer.
 * - The bottom hint bar states the controls; the rest of the window is the 3D view.
 */
class GameView final : public vn::appfw::gui::DocumentView,
                       public vn::appfw::gui::View3D,
                       public vn::graphics::FrameUpdate
{
  public:
    /**
     * @brief Creates the view and its widget tree for one demo document.
     *
     * @param document Demo document presented by this view; must outlive the view.
     */
    explicit GameView(GameDocument& document);

    /**
     * @brief Stops continuous rendering and unregisters the frame update.
     */
    ~GameView() override;

  public:
    /**
     * @brief Returns this view as the central page element.
     *
     * @return This view.
     */
    vn::appfw::gui::UIElement* content() override
    {
        return this;
    }

    /**
     * @brief Builds the scene on first activation, attaches the surface and starts continuous rendering.
     */
    void activate() override;

    /**
     * @brief Stops continuous rendering, cancels gestures and releases held movement keys.
     */
    void deactivate() override;

    /**
     * @brief Returns the picture request of this view's render control.
     *
     * @return The viewer, borrowed; never null.
     */
    vn::appfw::gui::Viewer* viewer() const override;

    /**
     * @brief Asks the render control for one frame.
     */
    void requestFrame() override;

    /**
     * @brief Advances the player by the frame interval and applies the resulting camera pose.
     *
     * @param context The engine's frame context carrying the measured interval.
     */
    void onFrame(const vn::graphics::FrameContext& context) override;

  private:
    /// Builds the scene, lighting, camera and manipulator once before the first attach.
    void buildScene();

    vn::appfw::gui::RenderControl* control_{ nullptr };
    QLabel*                        hint_{ nullptr };
    vn::sptr<vn::graphics::SceneView> view_;
    kit::Level                     level_;
    kit::Player                    player_;
    vn::sptr<WalkCameraManipulator> manipulator_;
    bool                           scene_built_{ false };
    bool                           frame_update_registered_{ false };
    bool                           active_{ false };
};

} // namespace gamedemo
