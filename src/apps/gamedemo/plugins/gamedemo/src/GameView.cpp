#include "GameView.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include <QGuiApplication>
#include <QLabel>
#include <QString>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

#include <vine/logging/Log.hpp>

#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/FrameContext.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/ShadingPath.hpp>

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

/// Far clip plane in world units; covers the town, crowd of lanterns and sky.
constexpr double kFarPlane = 420.0;

/// Continuous-render tick period in milliseconds (~60 Hz).
constexpr int kFrameIntervalMs = 16;

/**
 * @brief Reads an integer environment variable, falling back on absence or malformed text.
 *
 * @param name     Environment variable name.
 * @param fallback Value returned when unset or not an integer.
 * @return The parsed value.
 */
int readIntEnv(const char* name, int fallback) noexcept
{
    const char* text = std::getenv(name);
    if (text == nullptr || *text == '\0') {
        return fallback;
    }
    char*      end    = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    if (end == text || *end != '\0') {
        return fallback;
    }
    return static_cast<int>(parsed);
}

/**
 * @brief Reads a boolean environment variable (`1/true/on` vs `0/false/off`).
 *
 * @param name     Environment variable name.
 * @param fallback Value returned when unset or unrecognised.
 * @return The parsed flag.
 */
bool readBoolEnv(const char* name, bool fallback) noexcept
{
    const char* text = std::getenv(name);
    if (text == nullptr || *text == '\0') {
        return fallback;
    }
    if (std::strcmp(text, "1") == 0 || std::strcmp(text, "true") == 0 || std::strcmp(text, "on") == 0) {
        return true;
    }
    if (std::strcmp(text, "0") == 0 || std::strcmp(text, "false") == 0 || std::strcmp(text, "off") == 0) {
        return false;
    }
    return fallback;
}

/**
 * @brief Rounds a sample count down to the nearest power of two in [1, 8].
 *
 * @param value Requested sample count.
 * @return Legal sample count.
 */
int legalSampleCount(int value) noexcept
{
    if (value >= 8) {
        return 8;
    }
    if (value >= 4) {
        return 4;
    }
    if (value >= 2) {
        return 2;
    }
    return 1;
}

/**
 * @brief Spells one warm-up prepare status for logging.
 *
 * @param status Prepare status.
 * @return A stable lower-case name.
 */
const char* prepareStatusName(vn::graphics::PrepareReport::Status status)
{
    switch (status) {
    case vn::graphics::PrepareReport::Status::Prepared: return "prepared";
    case vn::graphics::PrepareReport::Status::NotReady: return "not ready";
    case vn::graphics::PrepareReport::Status::Refused: return "refused";
    case vn::graphics::PrepareReport::Status::Unsupported: return "unsupported";
    }
    return "unknown";
}

} // namespace

GameView::GameView(GameDocument& document)
  : DocumentView(document, new QWidget())
  , level_(kit::makeDemoLevel())
  , player_(level_)
  , life_token_(std::make_shared<bool>(true))
  , bench_frames_(std::max(0, readIntEnv("GAMEDEMO_BENCH_FRAMES", 0)))
{
    control_ = new vn::appfw::gui::RenderControl();

    auto* layout = new QVBoxLayout(impl<QWidget>());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(control_->impl<QWidget>(), 1);

    hint_ = new QLabel(QStringLiteral("WASD 移动 · 空格 跳跃 · 左键拖拽 视角"), impl<QWidget>());
    hint_->setAlignment(Qt::AlignCenter);
    layout->addWidget(hint_);

    // Alt-Tab can swallow key releases while a movement key is held; clear the held axes when the focus window
    // changes so the player never keeps walking with no key down. The connection is disconnected in the destructor
    // because the captured view can die before the page widget that owns the context object.
    focus_connection_ = QObject::connect(qGuiApp, &QGuiApplication::focusWindowChanged, control_->impl<QWidget>(), [this](QWindow*) {
        if (manipulator_ != nullptr) {
            manipulator_->resetInput();
        }
    });
}

GameView::~GameView()
{
    *life_token_ = false;
    active_ = false;
    QObject::disconnect(focus_connection_);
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
    if (bench_frames_ > 0 && !benchmark_started_) {
        startBenchmark(bench_frames_);
    }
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
    if (scene_ != nullptr) {
        scene_->update(context.elapsed_seconds);
    }
    manipulator_->apply();
    // Animated ring transforms and the firefly position buffer are content edits made at the frame boundary; publish
    // them together with the frame's camera/player side before returning so this frame draws the new state.
    if (view_ != nullptr) {
        view_->publishContent();
    }
    updateStatsLabel(context.elapsed_seconds);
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

    GameSceneOptions options;
    options.stress_level = std::clamp(readIntEnv("GAMEDEMO_STRESS", 1), 0, 256);
    transparent_scene_ = vn::make_shared<vn::graphics::Scene>();
    transparent_scene_->setName(u8"Game Demo Transparent");
    scene_ = std::make_unique<GameScene>(options);
    scene_->build(level_, *scene, *transparent_scene_);

    const auto camera = view_->camera();
    if (camera == nullptr) {
        VN_LOGW("gamedemo: the render control has no camera");
        return;
    }
    camera->setPerspective(kFieldOfViewDegrees, kNearPlane, kFarPlane);

    manipulator_ = vn::make_shared<WalkCameraManipulator>(camera.get(), &player_);
    view_->setManipulator(manipulator_);
    manipulator_->apply();

    const char* path_text = std::getenv("GAMEDEMO_PATH");
    const bool  deferred = path_text != nullptr && (std::strcmp(path_text, "deferred") == 0 || std::strcmp(path_text, "deferred_shadowed") == 0);
    const int   samples  = legalSampleCount(std::clamp(readIntEnv("GAMEDEMO_SAMPLES", deferred ? 1 : 4), 1, 8));
    const bool  shadows  = readBoolEnv("GAMEDEMO_SHADOWS", true);

    vn::graphics::BuiltinPipelineDesc desc;
    desc.camera      = camera;
    desc.content     = scene;
    desc.transparent = transparent_scene_;

    vn::graphics::BackgroundOptions background;
    background.map = scene_->sky();
    desc.background = background;

    desc.path    = deferred ? vn::graphics::ShadingPath::Deferred : vn::graphics::ShadingPath::Forward;
    desc.shadows = shadows;
    desc.samples = deferred ? 1u : static_cast<std::uint32_t>(samples);

    desc.gizmo.source_camera = camera;
    desc.gizmo.pixel_ratio   = control_->devicePixelRatio();
    desc.fps.enabled         = true;
    desc.fps.pixel_ratio     = control_->devicePixelRatio();

    const auto engine = control_->engine();
    pipeline_         = vn::graphics::BuiltinPipeline::build(engine, desc);
    if (pipeline_ == nullptr && desc.samples > 1u) {
        VN_LOGW("gamedemo: {}x MSAA was refused; retrying with one sample", desc.samples);
        desc.samples = 1u;
        pipeline_    = vn::graphics::BuiltinPipeline::build(engine, desc);
    }
    if (pipeline_ == nullptr && desc.shadows) {
        VN_LOGW("gamedemo: the shadowed chain was refused; retrying without shadows");
        desc.shadows = false;
        pipeline_    = vn::graphics::BuiltinPipeline::build(engine, desc);
    }
    if (pipeline_ == nullptr) {
        VN_LOGW("gamedemo: the built-in pipeline refused the scene");
        return;
    }

    (void)view_->setChain(pipeline_);
    if (const auto surface = control_->area(); surface != nullptr) {
        (void)surface->present(pipeline_->presentingPass());
    }

    if (engine != nullptr) {
        engine->addFrameUpdate(this);
        frame_update_registered_ = true;
    }

    scene_built_ = true;
    VN_LOGI("gamedemo: scene built (path={}, shadows={}, samples={}, stress={})", deferred ? "deferred" : "forward", shadows ? "on" : "off",
            deferred ? 1 : samples, options.stress_level);
}

void GameView::updateStatsLabel(double delta_seconds)
{
    if (hint_ == nullptr) {
        return;
    }
    if (delta_seconds > 0.0 && std::isfinite(delta_seconds)) {
        stats_elapsed_ += delta_seconds;
        ++stats_frames_;
    }
    if (stats_elapsed_ < 0.5 || stats_frames_ <= 0) {
        return;
    }

    const double fps       = static_cast<double>(stats_frames_) / stats_elapsed_;
    const double frame_ms  = 1000.0 * stats_elapsed_ / static_cast<double>(stats_frames_);
    std::uint64_t draws    = 0;
    double        gpu_ms   = -1.0;
    if (control_ != nullptr) {
        if (const auto engine = control_->engine(); engine != nullptr) {
            const auto report = engine->frameReport();
            if (report.counters.has_value()) {
                draws = report.counters->draws;
            }
            if (report.timing.has_value()) {
                gpu_ms = static_cast<double>(report.timing->gpu_micros) / 1000.0;
            }
        }
    }

    QString text = QStringLiteral("WASD 移动 · 空格 跳跃 · 左键拖拽 视角  |  %1 FPS · %2 ms · %3 draws")
                       .arg(fps, 0, 'f', 1)
                       .arg(frame_ms, 0, 'f', 1)
                       .arg(static_cast<qulonglong>(draws));
    if (gpu_ms >= 0.0) {
        text += QStringLiteral(" · GPU %1 ms").arg(gpu_ms, 0, 'f', 1);
    }
    hint_->setText(text);
    stats_elapsed_ = 0.0;
    stats_frames_  = 0;
}

void GameView::startBenchmark(int frames)
{
    if (benchmark_started_ || frames <= 0 || control_ == nullptr) {
        return;
    }
    const auto engine = control_->engine();
    if (engine == nullptr) {
        return;
    }
    benchmark_started_ = true;
    control_->setContinuousRendering(false);
    if (view_ != nullptr) {
        view_->publishContent();
    }

    if (std::getenv("GAMEDEMO_BENCH_WARMUP") != nullptr) {
        const auto began  = std::chrono::steady_clock::now();
        const auto report = engine->prepare();
        const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count();
        VN_LOGI("gamedemo bench warm-up: {} in {:.2f} ms - {} pass(es), {} draw packet(s), {} draw(s), built halves {}, sets {}, "
                "uploads {}, pipelines {}",
                prepareStatusName(report.status), static_cast<double>(micros) / 1000.0, report.passes, report.draw_packets, report.draws,
                report.halves, report.sets, report.uploads, report.pipelines);
    }

    struct Bench final : std::enable_shared_from_this<Bench>
    {
        GameView*             self{ nullptr };
        std::shared_ptr<bool> alive;
        int                   frames{ 0 };
        std::vector<double>   millis;

        void tick()
        {
            if (self == nullptr || alive == nullptr || !*alive) {
                return;
            }
            const auto began = std::chrono::steady_clock::now();
            self->control_->renderFrame();
            millis.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
            if (static_cast<int>(millis.size()) >= frames) {
                if (alive != nullptr && *alive) {
                    self->reportBenchmark(millis);
                }
                return;
            }
            const auto keep = shared_from_this();
            QTimer::singleShot(0, self->control_->impl<QWidget>(), [keep] { keep->tick(); });
        }
    };

    auto bench    = std::make_shared<Bench>();
    bench->self   = this;
    bench->alive  = life_token_;
    bench->frames = frames;
    bench->millis.reserve(static_cast<std::size_t>(frames));
    VN_LOGI("gamedemo bench: driving {} frame(s) from engine frame {}", frames, engine->frameNumber());
    bench->tick();
}

void GameView::reportBenchmark(const std::vector<double>& millis)
{
    const auto engine = control_ != nullptr ? control_->engine() : vn::sptr<vn::graphics::RenderEngine>{};
    if (engine != nullptr && !millis.empty()) {
        std::vector<double> steady(millis.begin() + 1, millis.end());
        std::sort(steady.begin(), steady.end());
        const auto percentile = [&steady](double fraction) {
            return steady.empty() ? 0.0 : steady[static_cast<std::size_t>(fraction * static_cast<double>(steady.size() - 1))];
        };
        double steady_sum = 0.0;
        for (const double value : steady) {
            steady_sum += value;
        }
        const double steady_mean = steady.empty() ? 0.0 : steady_sum / static_cast<double>(steady.size());

        engine->waitBetweenFrames();
        const auto report       = engine->frameReport();
        const auto passes       = report.counters ? report.counters->passes : 0;
        const auto draw_packets = report.counters ? report.counters->draw_packets : 0;
        const auto draws        = report.counters ? report.counters->draws : 0;

        VN_LOGI("gamedemo bench: {} frame(s), first {:.2f} ms; steady mean {:.2f}, median {:.2f}, p95 {:.2f}, max {:.2f} ms", millis.size(),
                millis.front(), steady_mean, percentile(0.5), percentile(0.95), steady.empty() ? 0.0 : steady.back());
        if (report.timing.has_value()) {
            VN_LOGI("gamedemo bench last frame: passes {}, draw packets {}, draws {}, gpu {:.2f} ms", passes, draw_packets, draws,
                    static_cast<double>(report.timing->gpu_micros) / 1000.0);
        }
        else {
            VN_LOGI("gamedemo bench last frame: passes {}, draw packets {}, draws {}, gpu not measured", passes, draw_packets, draws);
        }
    }

    if (active_ && control_ != nullptr) {
        control_->setContinuousRendering(true, kFrameIntervalMs);
        control_->requestFrame();
    }
}

} // namespace gamedemo
