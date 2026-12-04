#pragma once

#include <array>
#include <memory>
#include <vector>

#include <vine/async/Task.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/intrusive_ptr.hpp>

namespace vn::appfw::gui
{

class RenderControl;

}

namespace vn::demo
{

class DemoScene;

/**
 * @brief The demo's cube-map faces, read and decoded but NOT yet a CubeMap.
 *
 * This is the boundary the demo's start-up is split along. Reading a shipped 2048^2 face, decoding it and
 * box-filtering it down is the whole cost of the demo's start-up (measured 2026-09-26: 1765 ms of the
 * 1768 ms install()), and none of it touches a window, a widget or a scene - so it happens off the
 * application thread (see loadDemoCubeImagesAsync()). Turning the images into a CubeMap and hanging it on
 * the scene is a few microseconds and stays on the application thread, where the graphics objects belong
 * (see DemoScene::installContent()).
 *
 * The arrays are parallel to the face tables (kBoxCubeFaces / kSkyCubeFaces): slot i is face i's image.
 * A face that could not be read is null, and the group is only used when all six are there.
 */
struct DemoCubeImages {
    /// The BOX map's faces (256^2): what `env_box` samples.
    std::array<vn::intrusive_ptr<vn::imaging::Image>, 6> box;
    /// The SKY map's faces (512^2): what the chain's background samples (see BuiltinPipelineDesc::background).
    std::array<vn::intrusive_ptr<vn::imaging::Image>, 6> sky;
    /// Whether all six faces of each map were read (a group with a missing face is skipped, already reported).
    bool box_complete = false;
    bool sky_complete = false;
};

/**
 * @brief Reads, decodes and filters the demo's two cube maps, off the application thread.
 *
 * Pure data: file reads, JPEG decodes and an integer box filter, in twelve pool tasks run concurrently
 * (vn::async::run + whenAll, one face each), so the wall-clock cost is close to ONE face rather than
 * twelve - on the machine the numbers above were taken on, that is the difference between 1.8 s and a
 * fraction of a second. Nothing here creates a graphics object or touches a widget, which is what makes
 * it safe to run anywhere.
 *
 * Assets that are not there are reported - once per map - and the map is skipped: a cube map with a white
 * face would read as a shading bug (see the file's asset directory note).
 *
 * @return The staged faces; await it, then hand the result to DemoScene::installContent() on the
 *         application thread.
 */
vn::async::Task<DemoCubeImages> loadDemoCubeImagesAsync();

/**
 * @brief Finishes the demo's start-up in the background: reads the assets off the application thread, then has the
 * application thread hang them on the skeleton.
 *
 * The demo plugin calls this once the skeleton is built (DemoScene::install(), synchronous and on the application
 * thread) and then returns: the interface is up, and this brings the content in.
 *
 * The shape - and why it is the plugin's business rather than the framework's:
 *  1. `co_await loadDemoCubeImagesAsync()` reads, decodes and filters twelve 2048^2 faces CONCURRENTLY on the pool
 *     (~1.8 s of the app's start-up becomes a fraction of a second), leaving the application thread free: the startup
 *     frame keeps repainting, progress keeps being reported, nothing freezes;
 *  2. `MainThreadDispatcher::invokeOnMainThread()` hands the WHOLE install - the two CubeMaps and the scene nodes, which
 *     are graphics objects and belong to the application thread - over in one call, and **waits for it**: the task keeps
 *     its own thread and merely lends the application thread the piece that must run there. There is nothing between
 *     the two that could run anywhere else, so one delegation is enough.
 *
 * The work is fire-and-forget on purpose: the boot does not wait for it (the framework does not own a plugin's threads),
 * so the main window may come up a moment before the content does. It is owned by this coroutine's own frame (a
 * DetachedTask that captured the demo), so nothing else has to keep the demo alive.
 *
 * @param demo The demo whose skeleton is waiting for its content.
 */
void assembleDemoContentLater(std::shared_ptr<DemoScene> demo);

/**
 * @brief The demo content a demo plugin hangs on the shell's render control: content, overlays, diagnostic passes
 * and pipeline.
 *
 * The demo belongs to a content plugin, not to the shell: the shell owns the window, the dock layout and the Ribbon,
 * while this class owns what that view draws (the view answers the window through `gui::View3D::viewer()`).
 *
 * THE PICTURE IS THE DEMO'S, SO THE SHELL'S BUILT-IN SWITCHES DO NOT APPLY: `install()` builds and adopts the chain
 * itself, so the control's viewer does not own the picture (`Viewer::ownsPicture()` is false) - the shell View tab's
 * pipeline and recipe buttons (`set_pipeline_*`, `toggle_shadows`, `toggle_anti_aliasing`) grey out and neither path
 * is checked, while the shading-mode buttons keep working through this chain (a mode is a chain property).
 *
 * ONE CONTENT VOCABULARY, TWO COMPOSITIONS. The forward and Deferred examples draw the same content
 * wherever both paths can draw it identically, and each adds the slices only it can use (buildScene is
 * the one place that states how a path composes them):
 *  - opaque base: ground slab + lit box + cube-mapped box, in both paths;
 *  - G-buffer variety: the extra opaque blocks the Deferred geometry pass shades in one go, Deferred
 *    only - the forward path's variety is its own showcase;
 *  - forward showcase: wireframe / culling / custom-program / point-cloud / nested-transform slices,
 *    forward only, because the G-buffer geometry pass replaces each drawable's program with its own;
 *  - blended pair: the translucent box and the rainbow star cloud, which need a destination to blend
 *    against - drawn in the forward scene, or in the Deferred overlay scene the pipeline composites
 *    after the deferred-lit result (depth test on, depth write off);
 *  - background (sky): declared on the CHAIN for both paths - `BuiltinPipelineDesc::background` - so it is never
 *    content of the picture's scene, and the map is installed when it arrives (see installContent()).
 *
 * So a single Scene OBJECT cannot serve both paths, while the vocabulary can and does: what differs is
 * which slices a path may draw, and buildScene decides that in one place.
 */
class DemoScene {
  public:
    /**
     * @brief Binds the demo to the render control whose view it populates.
     *
     * @param control Render control owning the engine, view, camera and scene the demo builds into.
     */
    explicit DemoScene(vn::appfw::gui::RenderControl* control);

    /**
     * @brief Builds the demo's SKELETON: content and overlay scene roots, camera, diagnostic passes and the
     * pipeline - everything that does not need an asset.
     *
     * Must be called before the control is initialized (before the backend attaches), because the pipeline
     * is built from the passes registered here.
     *
     * It deliberately reads NO asset: the two cube maps are the expensive half of the demo's start-up and
     * arrive later (loadDemoCubeImagesAsync() + installContent()), which is what takes that half off the
     * application thread. The skeleton therefore declares the chain's BACKGROUND without a map - the
     * pass exists, disabled - and installContent() installs the environment into it.
     */
    void install();

    /**
     * @brief Hangs the staged cube maps on the skeleton: `env_box` in the content scene, and the sky as the
     *        chain's background.
     *
     * APPLICATION THREAD ONLY: it creates graphics objects (the two CubeMaps) and adds them to scenes the
     * render control is already drawing. The heavy half - reading, decoding, filtering - is behind it by
     * then (loadDemoCubeImagesAsync()).
     *
     * A map that is incomplete is skipped (the reader reported it), so a demo without its assets is the
     * scene the skeleton built and nothing else.
     *
     * @param images Staged faces for both maps.
     */
    void installContent(const DemoCubeImages& images);

    /**
     * @brief Dev switch (`VN_FRAME_PLAN`): logs the plan of the frame that just rendered.
     *
     * One line per pass - order, target, camera, content, clear, viewport, inputs / output, and how long THAT
     * PASS took to record last frame (see RenderEngine::frameTable). The answer to "what is this pipeline
     * actually drawing, in what order", without a debugger: the passes are whatever the switches above built.
     *
     * Call it after the first frame (the control's attach renders one), or every pass' timing reads zero.
     */
    void logFrameTable() const;

  private:
    /**
     * @brief Composes the scene content for one path and builds the overlay scene for it.
     *
     * @param deferred true for the Deferred path (opaque base + G-buffer variety, overlay with the
     *                 blended pair and a light rig), false for the forward path (opaque base + forward
     *                 showcase + blended pair).
     * @return The overlay scene the pipeline draws after the path's own result (never null).
     */
    vn::intrusive_ptr<vn::graphics::Scene> buildScene(bool deferred);

    /**
     * @brief Dev switch (`VN_BENCH_FRAMES`): drives that many frames and logs what they cost.
     *
     * @details
     * - The frames are the HOST's own (`RenderControl::renderFrame`), back to back on a zero-interval timer, so
     *   the number is a real host's frame cost - engine half, backend recording and present included - rather
     *   than a backend-only stopwatch.
     * - `VN_BENCH_WARMUP=1` runs `RenderEngine::prepare()` twice first and logs what it built: the first call is
     *   the load-time batch a host gates a load on, the second is the property that call exists for (an unchanged
     *   frame builds nothing).
     * - Called once the assets are installed, so the first measured frame is the one that uploads them and the
     *   rest are steady.
     *
     * @note
     * - A dev switch living beside the demo's other `VN_*` switches, not a product mode: it draws nothing of its
     *   own and reports one line per fact (the evidence a performance baseline is taken from).
     *
     * @return true when the switch drove the frames; false when it is off and the caller still owes its own frame.
     */
    bool runFrameBenchmark();

    /**
     * @brief Logs the result of runFrameBenchmark(): first frame, steady frames, and the last frame's counters.
     *
     * @param millis Wall time of each driven frame, in order (milliseconds).
     */
    void reportFrameBenchmark(const std::vector<double>& millis) const;

    /// Render control the demo builds into (owned by the shell's dock layout).
    vn::appfw::gui::RenderControl* control_;

    /// Content scene root the cube-mapped box is hung on later (see installContent()); owned by the scene.
    vn::intrusive_ptr<vn::graphics::Group> content_root_;
};

} // namespace vn::demo
