#pragma once

#include <memory>
#include <vector>

#include <QMetaObject>

#include <vine/Ptr.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/View3D.hpp>
#include <vine/graphics/FrameUpdate.hpp>

#include <gamedemo/kit/Level.hpp>
#include <gamedemo/kit/Player.hpp>

class QLabel;

namespace vn::graphics
{
class PassChain;
class Scene;
class SceneView;
} // namespace vn::graphics

namespace vn::appfw::gui
{
class RenderControl;
} // namespace vn::appfw::gui

namespace gamedemo
{

class GameDocument;
class GameScene;
class WalkCameraManipulator;

/**
 * @brief The demo's 3D view: one render control, the generated world scene and the first-person walker.
 *
 * @details
 * - Composition only: the view owns the render control, the player state and the scene builder, adopts one
 *   BuiltinPipeline chain for the dusk sky, shadows, glass/firefly transparent pass and HUD overlays, and registers
 *   itself as a frame update for continuous movement and animation.
 * - The upper part of the window is the render area; the bottom label shows the controls and a live frame-rate,
 *   frame-time, draw-count and GPU-time readout sampled from the engine's frame report.
 * - Environment switches for performance measurement: `GAMEDEMO_PATH` (`forward` or `deferred`),
 *   `GAMEDEMO_SAMPLES` (1/2/4/8), `GAMEDEMO_SHADOWS` (`0` disables the shadow map), `GAMEDEMO_STRESS` (lantern
 *   multiplier, 0..256), and `GAMEDEMO_BENCH_FRAMES` (drives N frames and logs CPU and GPU timing statistics).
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
     * @brief Stops continuous rendering, removes the frame update and disconnects the focus callback.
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
     * @brief Advances the player and animations by the frame interval, writes the camera and publishes content.
     *
     * @param context The engine's frame context carrying the measured interval.
     */
    void onFrame(const vn::graphics::FrameContext& context) override;

  private:
    /**
     * @brief Builds the world scenes, lighting, camera, manipulator and adopted pipeline once before first attach.
     */
    void buildScene();

    /**
     * @brief Feeds one frame interval into the label's frame-rate and engine-report readout.
     *
     * @param delta_seconds Measured interval between the two most recent frames.
     */
    void updateStatsLabel(double delta_seconds);

    /**
     * @brief Starts a frame-driving benchmark that logs timing statistics.
     *
     * @param frames Number of frames to drive and measure.
     */
    void startBenchmark(int frames);

    /**
     * @brief Logs the collected benchmark samples and engine counters, then resumes continuous rendering.
     *
     * @param millis Per-frame wall-clock durations in milliseconds.
     */
    void reportBenchmark(const std::vector<double>& millis);

  private:
    vn::appfw::gui::RenderControl*       control_{ nullptr };
    QLabel*                             hint_{ nullptr };
    kit::Level                          level_;
    kit::Player                         player_;
    vn::sptr<vn::graphics::Scene>       transparent_scene_;
    std::unique_ptr<GameScene>          scene_;
    vn::sptr<vn::graphics::SceneView>   view_;
    vn::sptr<vn::graphics::PassChain>   pipeline_;
    vn::sptr<WalkCameraManipulator>     manipulator_;
    QMetaObject::Connection             focus_connection_;
    std::shared_ptr<bool>               life_token_;
    bool                                scene_built_{ false };
    bool                                frame_update_registered_{ false };
    bool                                active_{ false };
    bool                                benchmark_started_{ false };
    int                                 bench_frames_{ 0 };
    double                              stats_elapsed_{ 0.0 };
    int                                 stats_frames_{ 0 };
};

} // namespace gamedemo
