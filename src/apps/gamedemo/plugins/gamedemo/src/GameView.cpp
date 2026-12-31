#include "GameView.hpp"

#include <QGuiApplication>
#include <QLabel>
#include <QVBoxLayout>
#include <QWindow>

#include <vine/Colorf.hpp>
#include <vine/logging/Log.hpp>

#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/ViewerOptions.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/FrameContext.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/Tool.hpp>

#include "GameDocument.hpp"
#include "GameScene.hpp"
#include "WalkCameraManipulator.hpp"

namespace gamedemo
{

namespace
{

/// Vertical field of view of the first-person camera in degrees.
constexpr double kFieldOfViewDegrees = 70.0;

/// Near clip plane in world units; small enough to stand close to a crate without clipping.
constexpr double kNearPlane = 0.05;

/// Far clip plane in world units; covers the 80 m ground slab and its perimeter.
constexpr double kFarPlane = 300.0;

/// Continuous-render tick period in milliseconds (~60 Hz).
constexpr int kFrameIntervalMs = 16;

} // namespace

GameView::GameView(GameDocument& document)
  : DocumentView(document, new QWidget())
  , level_(kit::makeDemoLevel())
  , player_(level_)
{
    control_ = new vn::appfw::gui::RenderControl();

    auto* layout = new QVBoxLayout(impl<QWidget>());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(control_->impl<QWidget>(), 1);

    hint_ = new QLabel(QStringLiteral("WASD 移动 · 左键拖拽 转动视角"), impl<QWidget>());
    hint_->setAlignment(Qt::AlignCenter);
    layout->addWidget(hint_);

    // Alt-Tab can swallow key releases while a movement key is held; clear the held axes when the focus window
    // changes so the player never keeps walking with no key down.
    QObject::connect(qGuiApp, &QGuiApplication::focusWindowChanged, control_->impl<QWidget>(), [this](QWindow*) {
        if (manipulator_ != nullptr) {
            manipulator_->resetInput();
        }
    });
}

GameView::~GameView()
{
    active_ = false;
    if (control_ == nullptr) {
        return;
    }
    control_->setContinuousRendering(false);
    if (frame_update_registered_) {
        if (const auto engine = control_->engine(); engine != nullptr) {
            engine->removeFrameUpdate(this);
        }
        frame_update_registered_ = false;
    }
}

void GameView::activate()
{
    if (!scene_built_) {
        buildScene();
    }
    if (!scene_built_) {
        return;
    }
    active_ = true;
    control_->init();
    control_->setContinuousRendering(true, kFrameIntervalMs);
    control_->renderFrame();
}

void GameView::deactivate()
{
    active_ = false;
    if (manipulator_ != nullptr) {
        manipulator_->resetInput();
    }
    if (view_ != nullptr) {
        view_->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    }
    if (control_ != nullptr) {
        control_->setContinuousRendering(false);
    }
}

vn::appfw::gui::Viewer* GameView::viewer() const
{
    return control_->viewer();
}

void GameView::requestFrame()
{
    control_->requestFrame();
}

void GameView::onFrame(const vn::graphics::FrameContext& context)
{
    if (!active_ || manipulator_ == nullptr) {
        return;
    }
    player_.advance(context.elapsed_seconds);
    manipulator_->apply();
}

void GameView::buildScene()
{
    view_ = control_->view();
    if (view_ == nullptr) {
        VN_LOGW("gamedemo: the render control has no SceneView");
        return;
    }

    const auto scene = view_->scene();
    if (scene == nullptr) {
        VN_LOGW("gamedemo: the render control has no scene");
        return;
    }
    scene->setName(u8"Game Demo");
    scene->setRoot(buildSceneRoot(level_));
    addSceneLighting(*scene);

    const auto camera = view_->camera();
    if (camera == nullptr) {
        VN_LOGW("gamedemo: the render control has no camera");
        return;
    }
    camera->setPerspective(kFieldOfViewDegrees, kNearPlane, kFarPlane);

    manipulator_ = vn::make_shared<WalkCameraManipulator>(camera.get(), &player_);
    view_->setManipulator(manipulator_);
    manipulator_->apply();

    vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
    recipe.path                           = vn::graphics::ShadingPath::Forward;
    recipe.shadows                        = true;
    recipe.samples                        = 4;
    recipe.stats_overlay                  = true;
    if (!control_->setRecipe(recipe)) {
        VN_LOGW("gamedemo: the render recipe was refused; falling back to a single-sample picture");
        recipe.samples = 1;
        if (!control_->setRecipe(recipe)) {
            VN_LOGW("gamedemo: the render recipe was refused again");
        }
    }

    vn::appfw::gui::ViewStyle style = control_->viewerOptions().style;
    style.background                = vn::Colorf(0.42f, 0.60f, 0.82f, 1.0f);
    style.show_stats                = true;
    if (!control_->setStyle(style)) {
        VN_LOGW("gamedemo: the picture style was refused");
    }

    if (const auto engine = control_->engine(); engine != nullptr) {
        engine->addFrameUpdate(this);
        frame_update_registered_ = true;
    }

    scene_built_ = true;
}

} // namespace gamedemo
