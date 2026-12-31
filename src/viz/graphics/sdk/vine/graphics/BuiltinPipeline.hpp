#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <optional>

#include <vine/math/Matrix3x3.hpp>
#include <vine/Ptr.hpp>

#include "Node.hpp"
#include "PassChain.hpp"
#include "PassScope.hpp"
#include "ShadingMode.hpp"
#include "ShadingPath.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class CubeMap;
class RenderEngine;
class Scene;
class ShaderProgram;
class ViewCube;

/**
 * @brief Optional HUD overlay: a world-orientation axis gizmo.
 *
 * @details
 * - The overlay's CONTENT is an AxisGizmo (its scene, its framing camera, its box) and the recipe declares the pass
 *   that shows it (a HUD-tagged PassDesc - see BuiltinPipeline::build): it is stacked above the window pass and
 *   mirrors the source camera's orientation each frame.
 * - When source_camera is null the overlay is disabled and nothing is added.
 */
struct VN_GRAPHICS_API AxisGizmoOptions {
    /** @brief Camera the gizmo mirrors (e.g. the view's primary camera).
     *
     * An empty handle disables the overlay.
     */
    sptr<Camera> source_camera;

    /** @brief Ratio between logical surface size and device pixels.
     *
     * Hosts on high-DPI displays supply their devicePixelRatio (default 1).
     */
    double pixel_ratio = 1.0;

    /** @brief Side length of the square gizmo viewport, in LOGICAL pixels; 0 keeps the gizmo's own default
     *  (`kAxisGizmoBoxSize`). */
    int box_size = 0;

    /** @brief Arrow length in world units (default 1). */
    double axis_length = 1.0;

    /** @brief The marker arrow's widest radius, as a fraction of @ref axis_length (default 0.09). */
    double thickness = 0.09;

    /** @brief Stacking offset inside the HUD stage (default 10).
     *
     * @note Relative to the other HUD overlay, not to the scene: the recipe places every overlay at
     *       PassStage::Overlay and adds this offset, so the HUD stays above the passes it annotates no matter
     *       what orders they took.
     */
    int order = 10;
};

/**
 * @brief Optional HUD overlay: a frame-rate readout in the bottom-right corner.
 *
 * @details
 * - The readout's CONTENT is an FpsOverlay and the recipe declares the pass that shows it (a HUD-tagged PassDesc),
 *   stacked above the window pass; it measures the actual render-loop frame rate and needs no source camera.
 * - Like the axis gizmo it is opt-in — set enabled to true to draw it (the app-shell demo enables it by default).
 */
struct VN_GRAPHICS_API FpsOverlayOptions {
    /** @brief Whether the readout is drawn. Disabled by default. */
    bool enabled = false;

    /** @brief Ratio between logical surface size and device pixels.
     *
     * Hosts on high-DPI displays supply their devicePixelRatio (default 1).
     */
    double pixel_ratio = 1.0;

    /** @brief Readout box width in LOGICAL pixels (default 56). */
    int width_px = 56;

    /** @brief Readout box height in LOGICAL pixels (default 27). */
    int height_px = 27;

    /** @brief Stacking offset inside the HUD stage (default 30, above the gizmo). */
    int order = 30;
};

/**
 * @brief Optional interactive HUD overlay: the top-right ViewCube.
 *
 * @details
 * - THE CUBE IS SUPPLIED, NOT CREATED HERE: its identity must survive a chain rebuild and the view's input router
 *   borrows that same instance (`SceneView::setNavigationChrome`). The composer (appfw's `Viewer` or a low-level host)
 *   owns one `ViewCube` per view, binds its source camera and registers it here; the builder only declares its HUD
 *   pass over the cube's own content/camera/viewport and layout callback.
 * - An empty `cube` adds no overlay. The cube's `onFrame()` mirrors the source camera and publishes its highlight;
 *   the layout callback re-anchors its top-right box on every surface resize.
 */
struct VN_GRAPHICS_API ViewCubeOptions {
    /** @brief The per-view cube instance to draw; empty disables the overlay. */
    sptr<ViewCube> cube;

    /** @brief Stacking offset inside the HUD stage (default 20, between the gizmo and the readout). */
    int order = 20;
};

/**
 * @brief Options of the BACKGROUND a recipe draws where nothing else was drawn (see BuiltinPipelineDesc::background).
 *
 * @details
 * - A BACKGROUND IS NOT A SURFACE: it is what a ray that reached nothing sees. The chain owns it as a SCENE OF ITS
 *   OWN drawn by a PASS OF ITS OWN, never as content of the picture's scene, because the picture's content is what
 *   the G-buffer pass overrides the program of, what the shadow pass frames and what the content's bounding box is
 *   measured from - and a world-sized box is all three of those things wrong (graphics-rendering.md §2.15).
 * - The pass the recipe builds draws the SDK's direction box with skyboxProgram() and skyboxRenderState(): the box
 *   follows whatever camera the chain draws with, its fragments hold the far plane's depth, and neither the host's
 *   scene nor the camera's far plane has to agree with the box about anything.
 * - THE MAP MAY ARRIVE LATE. An environment is usually streamed, so declaring a background with no map builds the
 *   pass DISABLED and BuiltinPipeline::setBackgroundMap turns it on once the cube map exists - the alternative, a
 *   chain rebuilt when an asset lands, would re-register every pass of the picture for one texture.
 */
struct VN_GRAPHICS_API BackgroundOptions {
    /** @brief The environment sampled in the direction of every ray that reached nothing; null draws none yet. */
    sptr<CubeMap> map;

    /** @brief Rotation from a WORLD direction to the direction the cube map is authored in, or unset when the map is
     *         already in the world's frame.
     *
     * @details
     * - A map authored Y-up shown in a Z-up world states the quarter turn here. It has to be a ROTATION: an axis swap
     *   has determinant -1 and MIRRORS the environment, which reads as looking into the sky instead of at it.
     * - It is baked into the direction channel of the box the recipe builds, so it belongs to the declaration: a
     *   different frame is a different BuiltinPipelineDesc, not a live switch.
     */
    std::optional<vn::math::Mat3d> world_to_map;
};

/**
 * @brief Options controlling BuiltinPipeline::build().
 *
 * @details
 * - The description of a built-in pipeline: WHAT to draw (camera, content, optional transparent scene), the ONE
 *   structural choice (path), and the per-pass options of the passes the path and the overlays need.
 * - Shadows split in TWO: the LIGHT owns the REQUEST (`Light::isCastingShadow` + `ShadowSettings` - which light casts,
 *   at what resolution, with what bias), because a light outlives any one chain and a scene may be drawn by several;
 *   the PICTURE owns whether it SHOWS them (`shadows`), because that is a property of this chain's output (see
 *   PassStage::Depth and .ai/design/graphics-rendering.md §2.7).
 * - THE BUILT-IN SHADOW PIPELINE'S BOUNDARY, in one place: it builds ONE shadow map per chain, for the FIRST enabled
 *   shadow-casting light of `content` whose kind is DIRECTIONAL (orthographic light camera) or SPOT (perspective
 *   light camera, eye at the light). Everything else casts nothing, and the build says which case it was:
 *   - a SECOND caster has no map — one map per chain is the rule, not a limit of the pass model;
 *   - a POINT caster never casts — its shadow is six faces of one map, which this pipeline does not build
 *     (backlog S6);
 *   - a path that has no lit shading to shadow (the host's own lighting program, or a mode that does not shade)
 *     builds no pass at all;
 *   - a caster of the TRANSPARENT scene casts nothing: the map is rendered from the opaque content, so blended
 *     content is shadowed BY it and does not cast INTO it.
 *   Each of the four is reported once per build (UnsupportedRequest) rather than leaving a silently unshadowed
 *   picture; a host that wants per-light shadows composes its own passes (see PassStage::Depth and the design doc
 *   above).
 */
struct VN_GRAPHICS_API BuiltinPipelineDesc {
    /** @brief Camera the produced scene passes frame (kept alive by the chain's declarations).
     *
     * @note A scene-pass recipe refuses to build without one (an empty handle is reported once per build).
     */
    sptr<Camera> camera;

    /** @brief Content scene the produced scene passes draw.
     *
     * @note A Deferred request needs one; null leaves the content passes contentless (a forward chain then draws
     *       nothing, a deferred one is refused).
     */
    sptr<Scene> content;

    /** @brief Optional forward-only (transparent / overlay) scene composited over the lit result.
     *
     * @details
     * - When set, the produced chain also renders this scene as transparent content composited over the lit opaque
     *   content WITH depth occlusion (alpha-blended geometry half behind the opaque scene is clipped correctly)
     *   instead of being drawn depth-less on top:
     *   - Forward: a depth-on pass stacked right after the main content pass in the same window render pass.
     *   - Deferred: the lighting pass shades into an off-screen composite target together with the opaque depth; this
     *     scene is drawn depth-on over it and the composite is presented to the window.
     * - The scene is lit by its own lights (like any forward pass).
     */
    sptr<Scene> transparent;

    /** @brief Optional BACKGROUND: what a ray that reached nothing sees (see BackgroundOptions).
     *
     * @details
     * - UNSET (the default) draws no background, and what an empty pixel holds is the path's own answer: the window's
     *   clear colour on the forward path, the deferred shading's debug grey on the deferred one.
     * - SET (even with a null map) makes the chain own one - a scene of its own, drawn by a pass of its own right
     *   after the shading and before any forward-only content, so that content blends ONTO the background instead of
     *   floating over an empty pixel.
     * - IT IS ALSO A STRUCTURAL CHOICE ON THE DEFERRED PATH: the background tests depth, and the depth it has to test
     *   against is the G-buffer's, so a deferred chain that declares one bakes its result into the off-screen
     *   composite (see BuiltinPipeline::kCompositeTarget) exactly as a transparent scene does.
     */
    std::optional<BackgroundOptions> background;

    /** @brief How the opaque content is shaded (the structural choice). */
    ShadingPath path = ShadingPath::Forward;

    /**
     * @brief Whether this picture DRAWS the shadows its lights ask for (see Light::setCastShadow).
     *
     * @details
     * - A SHOW FLAG, NOT A CASTER NOMINATION: the light states which shadow it wants and with what settings; this field
     *   states whether THIS picture draws shadows at all. `false` builds no shadow pass and nominates no light, so the
     *   picture is deliberately unshadowed - the answer a view's "shadows" switch gives.
     * - A SUPPRESSED PICTURE IS NOT A GAP: with `false` none of the four "this shadow was not built" reports fires
     *   (second caster / point caster / nothing to shade / transparent scene). Reporting a request the picture itself
     *   switched off would tell the host its picture differs from the one it asked for.
     * - IT DOES NOT DEPEND ON THE SHADING MODE (`B4`): whether the map has a reader is a STYLE question - a mode with
     *   no light term simply does not sample what this recipe declared, so a chain styled Unlit keeps rendering its
     *   declared shadow map for nothing. Letting the mode decide the pass set would make a style field structural,
     *   which is the defect a style change never rebuilding exists to rule out (see ViewStyle).
     * - It is a BUILD decision: a shadow map is a declared INPUT of the pass that samples it, so switching it is a
     *   recipe change, not a live toggle (see PassChain::setPassEnabled's leaf-pass rule).
     */
    bool shadows = true;

    /**
     * @brief Samples per pixel the picture is drawn with (1 = no multisampling; 0 is treated as 1).
     *
     * @details
     * - A FORWARD-PATH FIELD: a multisampled request builds an OFF-SCREEN PICTURE (linear RGBA16F colour and its own D24
     *   depth) whose passes draw the content, the background and the transparent scene, plus a `present` full-screen copy
     *   that shows the resolved picture in the window - a swap chain's sample count belongs to the platform (see
     *   RenderTarget::setSamples), so the window itself is never multisampled. The chain then states the pass that
     *   DRAWS as its picture pass (PassChain::setPicturePass), so a shading mode overrides the pass with geometry
     *   instead of the copy.
     * - THE PICTURE'S DEPTH IS DECLARED UNREAD (`RenderTarget::setDepthPromotion(false)`): the copy shows colour, so no
     *   depth picture is created, nothing is resolved when a pass ends, and a device with colour multisampling but no
     *   depth-resolve feature still draws it. The colour is RGBA16F and not RGBA8 for the same reason the G-buffer is:
     *   a lit intermediate that survives a hop to the window must not be linear light stored in 8 bits, or turning
     *   antialiasing on would change colour as well as edges (graphics-rendering.md 2.14).
     * - THE DEFERRED PATH CANNOT EXPRESS IT: geometry is rasterised ONCE into the G-buffer and the lighting pass is
     *   full-screen, so a resolved G-buffer would average computed colours rather than shade per sample. A Deferred
     *   request asking for samples is REFUSED with a reason (`engine.recipe.samples_refused_on_deferred_path`; build
     *   answers null); its answers to edge smoothing are a 2x SSAA composite or a post-process filter (backlog S9).
     * - ASK THE DEVICE FIRST: `Capabilities::limits.max_samples` is the largest count it builds, and the counts are
     *   powers of two. A count above that limit is refused by this build when the engine already has a device (one
     *   report naming the limit); a count that is not a sample count at all is refused by the backend, once. The same
     *   rule checks the extent a build bakes against `Limits::max_target_extent` (`engine.recipe.*_above_limit`).
     * - It sizes the picture the way the Deferred targets are sized (`offscreen_width` / `offscreen_height`, else the
     *   surface, else 640 x 360), and PassChain::resize() keeps it in step with the surface.
     * - A BUILD decision like `shadows`: the target's shape is part of every pipeline keyed by it, so changing it is a
     *   rebuild.
     */
    std::uint32_t samples = 1;

    /** @brief Size in pixels of the off-screen targets this recipe bakes (see samples about the rule).
     *
     * @details
     * - 0 (the default) uses the engine's current surface size, falling back to a fixed 640 x 360 when the surface is
     *   not known yet. It is the Deferred G-buffer / composite, or the multisampled Forward picture.
     * - THE INITIAL size only: the host keeps the targets in step with the surface via PassChain::resize(), which sizes
     *   every named target from the surface and the device pixel ratio - so a resolution that must stay smaller than
     *   the surface is stated by the host on the target, not by this field.
     * - The recipe registers them as named targets (BuiltinPipeline::kGBufferTarget / kCompositeTarget / kPictureTarget),
     *   which is what makes "this chain sizes what it draws into" a property of the chain.
     */
    int offscreen_width  = 0;
    int offscreen_height = 0;

    /** @brief Which layers of the CONTENT the built chain draws (see Node::setLayers / PassDesc::layer_mask).
     *
     * @details
     * - Stamped on every pass of the chain that walks this content (shadow, forward opaque, forward transparent,
     *   G-buffer, deferred transparent, preview): one recipe, one mask, so "this chain draws only casters" is a
     *   property of the recipe rather than of each pass the builder happens to create.
     * - A fullscreen pass walks no content, so the mask changes no draw there - but the passes that PRESENT the picture
     *   (the deferred lighting pass, or its present copy) still state it, because `frameResult().query.view` /
     *   `query.snapshot` describe them and a query against the picture must aim with the picture's own selection.
     *   The HUD / gizmo overlays are not stamped: they are UI, and a content selection must not hide the reader's own
     *   tools.
     * - kAllLayers (the default) draws every layer, which is what a host that never heard of layers gets. A mask of 0
     *   draws no content at all (reported once as a frame-plan problem).
     */
    std::uint32_t layer_mask = kAllLayers;

    /** @brief Deferred G-buffer geometry program (one scene traversal -> MRT).
     *
     * @details
     * - Must write the canonical four outputs the builder's G-buffer declares (albedo / view normal + shininess /
     *   specular / view position; see the builder docs).
     * - Optional: when omitted, BuiltinPipeline::build() supplies its built-in temporary default program.
     */
    sptr<ShaderProgram> gbuffer_program;

    /** @brief Deferred fullscreen lighting program (samples the G-buffer).
     *
     * @details
     * - Runs as the window pass and shades from the resolved G-buffer attachments.
     * - Optional: when omitted, BuiltinPipeline::build() supplies its built-in temporary default program.
     */
    sptr<ShaderProgram> lighting_program;

    /** @brief Optional axis-gizmo HUD overlay stacked above the window pass.
     *
     * @note Disabled when AxisGizmoOptions::source_camera is null.
     *
     * @note A PRESET, not the extension point: the built-in recipe registers this overlay through
     *       `addOverlay(role, content, desc, layout)`, the same public door a host uses. A third HUD layer is a
     *       call there, not another field here, so this description never grows a case per overlay (`G8`).
     */
    AxisGizmoOptions gizmo;

    /** @brief Optional frame-rate readout HUD overlay (bottom-right corner).
     *
     * @note Opt-in (like the gizmo); the app-shell demo enables it by default via FpsOverlayOptions::enabled = true.
     *
     * @note The same preset rule as `gizmo` above: `addOverlay` is how an overlay enters a chain, and this field only
     *       states the options of the readout the library ships.
     */
    FpsOverlayOptions fps;

    /** @brief Optional interactive top-right ViewCube HUD overlay (see ViewCubeOptions). */
    ViewCubeOptions view_cube;
};

/**
 * @brief The two built-in pictures, as recipes over a general PassChain.
 *
 * @details
 * - THE RECIPE, NOT THE CHAIN: every function here answers a `PassChain` - the handle that owns the passes and their
 *   registration - and keeps no runtime state of its own. The request is a value (BuiltinPipelineDesc), the result is
 *   the chain, and the recipe's vocabulary (the roles and target names it registers) is public constants so a host
 *   can address what the recipe built instead of string-matching it.
 * - A host that wants its own composition does not come here: it states its passes on a PassChain (addPass / apply)
 *   or through RenderEngine::applyPlan. This type exists because the two shipped pictures are products - what
 *   PipelineRecipe::path selects and what the shell's View tab shows - not because composition needs a recipe.
 * - Structural passes (shadow, G-buffer, lighting, background, present) are chosen by a DIFFERENT REQUEST VALUE, never
 *   by a switch: they are declared consumers of each other, and disabling a producer would leave its consumer bound
 *   to a pass that no longer runs.
 */
class VN_GRAPHICS_API BuiltinPipeline final {
  public:
    /** @brief Role of the forward path's content pass (the picture the forward recipe draws). */
    inline static constexpr const char8_t kMainRole[] = u8"main";
    /** @brief Role of the depth-only shadow pass (see BuiltinPipelineDesc's shadow boundary). */
    inline static constexpr const char8_t kShadowRole[] = u8"shadow";
    /** @brief Role of the blended (transparent / overlay) pass, when the request declares one. */
    ///
    /// A leaf pass, so a host may switch it off and on without a rebuild (PassChain::setPassEnabled) - which is why it is
    /// addressable at all: it is the one content pass of a picture a viewer can hide while keeping the opaque scene.
    inline static constexpr const char8_t kTransparentRole[] = u8"forward_transparent";
    /** @brief Role of the background pass (see BackgroundOptions). */
    inline static constexpr const char8_t kBackgroundRole[] = u8"skybox";
    /** @brief Role of the axis-gizmo HUD pass (see AxisGizmoOptions). */
    inline static constexpr const char8_t kGizmoRole[] = u8"gizmo";
    /** @brief Role of the frame-rate readout HUD pass (see FpsOverlayOptions). */
    inline static constexpr const char8_t kStatsRole[] = u8"stats";
    /** @brief Role of the interactive ViewCube HUD pass (see ViewCubeOptions). */
    inline static constexpr const char8_t kViewCubeRole[] = u8"view_cube";

    /** @brief Name of the off-screen G-buffer target (Deferred path). */
    inline static constexpr const char8_t kGBufferTarget[] = u8"gbuffer";
    /** @brief Name of the off-screen composite target (Deferred path with forward-only content). */
    inline static constexpr const char8_t kCompositeTarget[] = u8"composite";
    /** @brief Name of the off-screen multisampled picture (Forward path with samples > 1). */
    inline static constexpr const char8_t kPictureTarget[]   = u8"picture";

  public:
    /**
     * @brief Builds the chain @p desc describes, registering its passes on @p engine.
     *
     * @details
     * - The ONE build entry: the request is a value and the result is a handle that owns the registration - dropping
     *   it takes its passes out of the frame (see PassChain). No separate builder object has to be kept alive or
     *   kept in step with the request.
     * - A build that cannot assemble the requested picture (a Deferred path without camera/content, a Deferred picture
     *   asked for multisampling, a shape above the device's own limits) answers per the same rules as ever: the path
     *   built is `desc.path`, and a refusal answers null after reporting once (see `samples` and the shadow boundary
     *   above).
     * - A REBUILD IS THE SAME SCOPE RESTATED: a host that replaces a view's chain passes `view->passScope()`, so the
     *   replacement updates the rows in place (the node, and everything the backend keyed by it, survives) instead of
     *   colliding with the rows the outgoing chain still owns. Without a scope the chain mints and owns its own - right
     *   for a one-off chain, wrong for a rebuild.
     *
     * @param engine Engine the passes are registered on (an empty handle answers null: nothing could be built).
     * @param desc   What to build (see BuiltinPipelineDesc).
     * @param scope  The contributor scope the rows belong to (invalid: the chain itself, see above).
     * @return The built chain, or null when the request cannot be assembled on @p engine.
     */
    [[nodiscard]] static sptr<PassChain> build(const sptr<RenderEngine>& engine, const BuiltinPipelineDesc& desc, PassScope scope = {});

    /**
     * @brief Answers whether a picture built on @p path can express @p mode (see PassChain::canExpress).
     *
     * @details
     * - THE PATH IS THE WHOLE ANSWER (`G1`): a mode is a per-geometry override on the pass that turns geometry into
     *   the picture, and only the FORWARD picture has such a pass - the DEFERRED picture is a full-screen shading of
     *   a G-buffer with no geometry left to shade, so it expresses `Lit` (the absent override) and nothing else. A
     *   multisampled forward picture bakes and presents through a copy, but its PICTURE is still the content pass
     *   (see PassChain::setPicturePass), so its answer is the forward one.
     * - THE DESCRIPTION-SIDE ASK: a caller that has to refuse a request before anything is replaced cannot ask a
     *   chain it has not built yet - and asking by building would already have restated the scope's rows. So this
     *   answers for the shape a build would assemble, while `PassChain::canExpress` answers for the chain that build
     *   produced: ONE RULE, TWO DOORS, tied together by a test so they cannot drift.
     * - It asks about the PATH, not about a built chain: a control that only holds a request can grey a button
     *   without assembling anything (`D12`).
     *
     * @param path The structural choice a build would take (see BuiltinPipelineDesc::path).
     * @param mode Mode to test.
     * @return true when a picture built on @p path can be drawn in @p mode.
     */
    static bool canExpress(ShadingPath path, ShadingMode mode) noexcept;

    /**
     * @brief Answers whether a picture built on @p path can be drawn with @p samples samples per pixel.
     *
     * @details
     * - THE SAME KIND OF ASK for the other structural field a control greys: the DEFERRED path rasterises geometry
     *   ONCE into the G-buffer and shades in a full-screen pass, so resolving a multisampled G-buffer would average
     *   COMPUTED colours rather than shade per sample. `build` refuses such a request
     *   (`engine.recipe.samples_refused_on_deferred_path`), and this is that rule asked without building.
     * - The DEVICE's ceiling is a different question (`Capabilities::limits::max_samples`, refused at build time with
     *   the requested / supported pair): a control that wants to grey an unsupported count asks the device.
     *
     * @param path    The structural choice a build would take.
     * @param samples Samples per pixel to test (0 and 1 mean "no multisampling", always expressible).
     * @return true when a picture built on @p path can carry @p samples.
     */
    static bool canSample(ShadingPath path, std::uint32_t samples) noexcept;

    /**
     * @brief Installs the environment the chain's background samples (see BackgroundOptions).
     *
     * @details
     * - THE ONE WAY TO CHANGE IT AT RUNTIME, because the map and the pass' enabled flag are one answer: a map nobody
     *   draws and a draw with no map are both mistakes, and two calls could leave the chain in either state.
     * - A null @p map switches the background OFF (the pass stops drawing); the chain keeps its scene and its row, so
     *   a later map needs no rebuild and costs no registration.
     * - The scene the chain owns is re-published by the next PassChain::publishContent(), so a frame that had already
     *   collected it keeps the picture it started with (see Scene::publish).
     * - ONLY THE RECIPE'S OWN BACKGROUND ANSWERS: a chain with no row under `kBackgroundRole` reports the absent role
     *   once and answers `NotStated`; a row under that role that this recipe did not build is also `NotStated` and is
     *   left untouched (no map is installed and its enabled flag is not changed), so a host's own pass that happens to
     *   use the role is never switched off.
     * - AN ENGINE REFUSAL IS NOT "NO BACKGROUND": the commit's `Invalid` / `Refused` answer travels unchanged, so a
     *   host can distinguish a missing background from a plan that needs editing or a retry between frames.
     *
     * @param chain The chain a build with BuiltinPipelineDesc::background produced.
     * @param map   The environment to sample, or null to draw no background.
     * @return `Applied` when this chain has the recipe's background and now samples @p map; `NotStated` when it has
     *         no recipe background (absent role, or a foreign row under the role); otherwise the commit's
     *         `Invalid` / `Refused` answer, with nothing changed.
     */
    [[nodiscard]] static ChainOutcome setBackgroundMap(PassChain& chain, sptr<CubeMap> map);

  private:
    BuiltinPipeline() = delete;
};

VN_GRAPHICS_NS_END
