#include "BuiltinPipelineBuilder.hpp"

#include <cmath>
#include <optional>
#include <vector>

#include <vine/Format.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/geom/spatial/BoxSolid.hpp>
#include <vine/geom/spatial/SolidTessellation.hpp>
#include <vine/graphics/AxisGizmo.hpp>
#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/ChainPresets.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/graphics/ViewCube.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>

#include "EngineDiagnostics.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

namespace
{

/**
 * @brief Builds the scene a declared background is drawn from (the definition below states the whole contract).
 *
 * @param options The declaration (see BackgroundOptions).
 * @return The scene the background pass draws (a Backdrop).
 */
sptr<Scene> makeBackgroundScene(const BackgroundOptions& options);

/**
 * @brief The background's SCENE: the sky box the pass draws, plus the material its geometry samples.
 *
 * @details
 * - It is a Scene, not a second content object beside one, so the chain owns it the way it owns every scene it draws
 *   (PassChain::addOwnedScene) and the map switch reaches it through the pass that draws it - no extra handle and no
 *   recipe state on the chain.
 * - The MATERIAL's write and the PASS' visibility are one answer, and BuiltinPipeline::setBackgroundMap is the one
 *   verb that states both; setEnvironment is deliberately only the material half.
 */
class Backdrop final : public Scene {
    VN_OBJECT_META(Backdrop, Scene);

  public:
    explicit Backdrop(sptr<Material> material)
      : material_(std::move(material))
    {}

    /**
     * @brief Writes the environment the background samples.
     *
     * @note This is the MATERIAL half only: the pass' enabled flag is the other half of one answer, and
     *       BuiltinPipeline::setBackgroundMap states both in one call.
     *
     * @param map Environment to sample, or null to clear the slot.
     */
    void setEnvironment(sptr<CubeMap> map)
    {
        if (map != nullptr) {
            material_->setTexture(vn::graphics::TextureSlot::BaseColor, std::move(map));
        }
        else {
            material_->clearTexture(vn::graphics::TextureSlot::BaseColor);
        }
    }

  private:
    sptr<Material> material_;
};

/**
 * @brief Whether a spot light's cone fits the single perspective shadow map the built-in chain builds.
 *
 * @details
 * - ONE PREDICATE FOR TWO READERS: `shadowCaster` chooses the caster and `reportRequestedShadows` counts the
 *   shadow-casting spots a perspective map cannot cover. Both must agree on which cone is shadowable, or the report
 *   and the pass describe different lights.
 *
 * @param light The light to judge.
 * @return true for every light except a spot whose outer cone exceeds `kMaxSpotShadowConeDegrees`.
 */
bool spotConeFitsShadowMap(const Light& light) noexcept
{
    return light.type() != LightType::Spot || light.outerConeAngle() <= kMaxSpotShadowConeDegrees;
}

/**
 * @brief Whether a content box cannot be a real scene: a non-finite coordinate or one past any authored model.
 *
 * @details
 * - A coordinate past `1e12` (millimetres: a million kilometres) is orders of magnitude beyond an authored model,
 *   while a corrupt vertex (for example an uninitialised `Poly_Triangulation` slot, `.ai/design/brep-operations.md`
 *   P11) lands there or is non-finite. The shadow matrix builders would otherwise throw out of the build with only
 *   the Camera's generic message, leaving no trace of the extent that caused it.
 *
 * @param bounds Content bounding box the shadow camera is fitted to.
 * @return true when any corner coordinate is non-finite or outside +/- 1e12; an empty box answers false.
 */
bool shadowBoundsLookImplausible(const vn::geom::spatial::Aabbd& bounds) noexcept
{
    if (!bounds.isValid()) {
        return false; // no visible content: the builders' default box is a legal fallback
    }
    const auto   low       = bounds.min();
    const auto   high      = bounds.max();
    const double values[6] = { low.x, low.y, low.z, high.x, high.y, high.z };
    for (const double value : values) {
        if (!std::isfinite(value) || value > 1.0e12 || value < -1.0e12) {
            return true;
        }
    }
    return false;
}

/**
 * @brief What one scene's shadow-casting lights resolve to for the built-in chain.
 *
 * @details
 * - ONE VALUE FOR THE THREE COUNTS, so the report classifies them in the same scan that counts them instead of
 *   carrying three separate out-parameters through the loop.
 */
struct ShadowCasterCount {
    std::size_t representable{ 0 };   ///< Enabled casters a 2D shadow map represents.
    std::size_t unrepresentable{ 0 }; ///< Enabled casters no 2D shadow map represents (a point light).
    std::size_t wide_spots{ 0 };      ///< Enabled spot casters wider than a perspective map covers.

    /** @brief Gets every enabled caster this scene asks to shadow with. */
    std::size_t total() const noexcept
    {
        return representable + unrepresentable + wide_spots;
    }
};

} // namespace

BuiltinPipelineBuilder::BuiltinPipelineBuilder(const sptr<RenderEngine>& engine, PassScope scope)
  : engine_(engine)
  , scope_(scope)
{}

sptr<PassChain> BuiltinPipelineBuilder::build(const BuiltinPipelineDesc& request)
{
    if (engine_ == nullptr) {
        return nullptr;
    }
    shadows_built_ = 0;
    // The chain IS its registration: each pass is filed with it as owner, so a build that stops half way (or a host
    // that drops the handle) takes its passes back out of the frame. The handles are leases; the engine may die
    // first and the chain then answers "gone" instead of reaching into freed memory.
    auto pipeline = vn::make_shared<PassChain>(engine_->passes(engine_), engine_->diagnostics(engine_), scope_);
    // THE BACKGROUND'S CONTENT IS BUILT BEFORE THE ROWS: the pass it is drawn by references it and the live map switch
    // writes into its material, so the chain takes both in hand here - once, rather than from inside a recipe (see
    // BuiltinPipelineDesc::background). It is a SCENE OF ITS OWN on purpose: content would be re-programmed by the
    // G-buffer pass, framed by the shadow fit and measured by the content bounding box (graphics-rendering.md §2.15).
    if (request.background.has_value()) {
        background_scene_ = makeBackgroundScene(*request.background);
        pipeline->addOwnedScene(background_scene_); // the chain publishes what it draws (see publishContent)
    }
    // THE PATH THE REQUEST NAMES IS THE PATH BUILT (`B4`): a shading mode is a STYLE, so it never decides the pass set -
    // a mode the built picture cannot express is refused by the chain (PassChain::setShadingMode), not repaired into a
    // different picture here. NOTHING IS APPLIED HERE - the recipe states every row (the optional overlays included)
    // and BuiltinPipeline::build commits the shape once, so an overlay may read a name a pass below it publishes.
    const ShadingPath path = request.path;
    const bool        ok   = (path == ShadingPath::Forward) ? buildForwardPath(*pipeline, request) : buildDeferredPath(*pipeline, request);
    if (!ok) {
        return nullptr;
    }
    reportRequestedShadows(request);
    if (!attachOverlays(*pipeline, request)) {
        return nullptr;
    }
    return pipeline;
}

namespace
{

/**
 * @brief The background's direction box: a drawable no view's frustum may cull.
 *
 * @details
 * - The skybox vertex stage centres the unit box on the eye and scales it for the window, so the box's authored
 *   world-space position is NOT where it is drawn. A leaf bound around the origin lets frustum culling drop the entire
 *   background as soon as the camera looks away from that point; reporting no boundary at all (both in its own frame
 *   and in world space) makes the draw-list fold mark the row UNBOUNDED, which is the engine's statement for "no box
 *   can promise this is out of the frustum".
 */
class BackgroundGeometry final : public Geometry {
    VN_OBJECT_META(BackgroundGeometry, Geometry);

  public:
    /**
     * @brief Reports no world-space bound so no view can cull the direction box.
     *
     * @return An invalid box.
     */
    Aabbd boundingBox() const override
    {
        return Aabbd::empty();
    }

    /**
     * @brief Reports no own-frame bound so the draw-list fold marks the background uncullable.
     *
     * @return No box.
     */
    std::optional<Aabbd> subtreeBounds() const override
    {
        return std::nullopt;
    }
};

/**
 * @brief Builds the scene a declared background is drawn from: the SDK's direction box, its program, its state.
 *
 * @details
 * - THE GEOMETRY IS A UNIT DIRECTION BOX: every vertex carries its own centre-to-vertex VECTOR as the texcoord the
 *   fragment stage samples the cube map with (three components - see Geometry::setTexcoords3), which is what makes
 *   the sampler a `samplerCube` and the interpolated value the direction of the ray leaving through that fragment.
 *   The box is a UNIT cube because the vertex stage centres it on the eye and scales it to the window: whoever draws
 *   it, its size is not part of the picture (see builtin_skybox.vert).
 * - THE BOX IS UNBOUNDED: its authored position is the world origin, not the eye, so a frustum test against a box
 *   around the origin would cull the whole sky whenever the camera looks away from that point.
 * - The DIRECTION is re-expressed in the map's authored frame when the declaration states one (a map authored Y-up
 *   shown in a Z-up world). Applying the rotation here, to the channel, and not to a transform, is what keeps it a
 *   rotation of the ENVIRONMENT rather than of the box.
 * - The program and the state are the SDK's own pair (`skyboxProgram` / `skyboxRenderState`): a background drawn with
 *   one of them and not the other is the defect those two exist to make impossible (see BuiltinShaders.hpp).
 *
 * @param options The declaration (see BackgroundOptions).
 * @return The scene the background pass draws.
 */
sptr<Scene> makeBackgroundScene(const BackgroundOptions& options)
{
    const vn::geom::spatial::Triangulationf box = vn::geom::spatial::tessellateSolid(vn::geom::spatial::BoxSolidf{ 1.0F, 1.0F, 1.0F });

    std::vector<vn::math::Vec3f> directions;
    directions.reserve(box.positions.size());
    for (const vn::math::Vec3f& corner : box.positions) {
        if (options.world_to_map.has_value()) {
            const vn::math::Mat3d& to_map = *options.world_to_map;
            const auto             row    = [&corner, &to_map](std::size_t index) {
                return static_cast<float>(to_map.element(index, 0) * corner.x + to_map.element(index, 1) * corner.y + to_map.element(index, 2) * corner.z);
            };
            directions.emplace_back(row(0), row(1), row(2));
        }
        else {
            directions.emplace_back(corner.x, corner.y, corner.z);
        }
    }

    auto geometry = vn::make_shared<BackgroundGeometry>();
    geometry->setName(u8"skybox");
    geometry->setPositions(packAttribute(box.positions));
    geometry->setNormals(packAttribute(box.normals));
    geometry->setTexcoords3(packAttribute(directions));
    Primitive draw;
    draw.indices = Primitive::IndexSpan::whole(packIndices(box.indices));
    // setPositions states a non-indexed default draw; the indexed one REPLACES it - appending would keep the default
    // and draw the vertices as triangles across face boundaries, which smears the map across the box.
    geometry->setPrimitive(0U, std::move(draw));

    auto material = vn::make_shared<Material>();
    // The sky program samples the map and multiplies nothing, so the map IS the colour; white is stated so the slot
    // says what it means rather than relying on a material default nobody reads.
    material->setBaseColor(vn::Colorf::kWhite);
    material->setTexture(TextureSlot::BaseColor, options.map);
    geometry->setMaterial(material);
    geometry->setProgram(skyboxProgram());

    // THE STATE IS CONTENT's here, not the pass': `PassRenderState::depth` is a POLICY for content that authored none
    // (see StateResolution.hpp), so a sky that let the pass decide would inherit the pass' test/write/compare and
    // write the far plane over the whole rectangle.
    auto root = vn::make_shared<StateNode>();
    root->setName(u8"skybox_root");
    const RenderState state = skyboxRenderState();
    // The two items skyboxRenderState() is made of; an item added there has to be applied here too (the pair is the
    // contract, and this is the one other place that has both halves in hand).
    if (state.depth.has_value()) {
        root->setDepth(*state.depth);
    }
    if (state.cullMode.has_value()) {
        root->setCullMode(*state.cullMode);
    }
    root->addChild(geometry);

    auto scene = vn::make_shared<Backdrop>(std::move(material));
    scene->setName(u8"skybox");
    scene->setRoot(root);
    return scene;
}

} // namespace

bool BuiltinPipelineBuilder::attachOverlays(PassChain& pipeline, const BuiltinPipelineDesc& request)
{
    // HUD overlays, stacked at one stage: what orders them against each other is
    // their own stacking offset inside it (see AxisGizmoOptions::order), not a
    // number that has to stay bigger than the passes below.
    const int overlay_base = passStageOrder(PassStage::Overlay);
    bool      declared     = true;

    // An axis gizmo, mirroring the source camera. Re-anchored through
    // PassChain::resize.
    if (request.gizmo.source_camera != nullptr) {
        auto gizmo = vn::make_shared<AxisGizmo>();
        gizmo->setSourceCamera(request.gizmo.source_camera);
        gizmo->setPixelRatio(request.gizmo.pixel_ratio);
        if (request.gizmo.box_size > 0) {
            gizmo->setBoxSize(request.gizmo.box_size);
        }
        // One style, one rebuild: the two scalars the options carry are the marker's length and its widest radius.
        AxesStyle style;
        style.length       = request.gizmo.axis_length;
        style.tip_radius   = request.gizmo.thickness;
        style.shaft_radius = style.tip_radius * kAxesShaftToTipRatio;
        gizmo->setStyle(style);

        // The gizmo is CONTENT (its scene, its framing camera, its box); the pass that draws it is a
        // declaration like every other one - which is why the name and the HUD placement are stated here instead
        // of being inherited from a pass subclass (see PassDesc). The per-frame work is the object's own
        // (FrameUpdate: it mirrors the source camera when the chain updates its overlays).
        PassDesc desc;
        desc.name          = u8"axis_gizmo";
        desc.stage         = PassStage::Overlay;
        desc.order         = overlay_base + request.gizmo.order;
        desc.camera        = gizmo->camera();
        desc.content       = gizmo->content();
        desc.viewport      = gizmo->boxViewport();
        // A HUD OWNS THE DEPTH INSIDE ITS BOX: the pass keeps the colour it is drawn over and resets only the depth in
        // its rectangle, then tests and writes - so the marker's arrows occlude each other like the solids they are,
        // while the scene underneath is never occluded by them. ONE VALUE states both halves (see AttachmentPolicy);
        // stating only the policy would test the arrows against the SCENE's depth, which has nothing to do with
        // their own.
        desc.attachments  = AttachmentPolicy::depthOnly();
        desc.state.depth  = DepthPolicy::TestAndWrite;
        // Registered through the same public entry a host uses (see PassChain::addOverlay): the recipe states the
        // overlay's CONTENT, the label its pass carries, and how it re-anchors itself - a third overlay is another
        // call, not a change to PassChain. The layout KEEPS THE CONTENT ALIVE (the chain borrows it) and ANSWERS the
        // rectangle the pass draws into.
        const bool gizmo_declared = pipeline.addOverlay(String(BuiltinPipeline::kGizmoRole), gizmo.get(), desc, [gizmo](int width, int height, double ratio) {
            gizmo->setPixelRatio(ratio);
            gizmo->onSurfaceResized(width, height);
            return gizmo->boxViewport();
        });
        declared                  = declared && gizmo_declared;
    }

    // The interactive ViewCube (top-right corner): the caller owns the cube instance (its identity must survive a
    // chain rebuild and the view's control registration). The builder only declares its HUD pass over the cube's
    // content/camera/box; the layout callback re-anchors the top-right box on every resize.
    if (request.view_cube.cube != nullptr) {
        const sptr<ViewCube> cube = request.view_cube.cube;
        PassDesc desc;
        desc.name          = u8"view_cube";
        desc.stage         = PassStage::Overlay;
        desc.order         = overlay_base + request.view_cube.order;
        desc.camera        = cube->camera();
        desc.content       = cube->content();
        desc.viewport      = cube->boxViewport();
        desc.attachments   = AttachmentPolicy::depthOnly();
        desc.state.depth   = DepthPolicy::TestAndWrite;
        const bool cube_declared = pipeline.addOverlay(String(BuiltinPipeline::kViewCubeRole), cube.get(), desc,
                                                       [cube](int width, int height, double ratio) {
                                                           cube->setPixelRatio(ratio);
                                                           cube->onSurfaceResized(width, height);
                                                           return cube->boxViewport();
                                                       });
        declared = declared && cube_declared;
    }

    // A frame-rate readout (bottom-right corner). It measures the actual
    // render-loop rate and needs no source camera, so it is opt-in through
    // FpsOverlayOptions::enabled.
    if (request.fps.enabled) {
        auto fps = vn::make_shared<FpsOverlay>();
        fps->setPixelRatio(request.fps.pixel_ratio);
        fps->setSize(request.fps.width_px, request.fps.height_px);

        PassDesc desc;
        desc.name          = u8"fps_overlay";
        desc.stage         = PassStage::Overlay;
        desc.order         = overlay_base + request.fps.order;
        desc.camera        = fps->camera();
        desc.content       = fps->content();
        desc.viewport      = fps->boxViewport();
        desc.attachments   = AttachmentPolicy::drawOver();
        desc.state.depth   = DepthPolicy::Disabled;
        // The readout measures and repaints itself when the chain updates its overlays (FrameUpdate); the layout keeps
        // it alive (see addOverlay).
        const bool stats_declared = pipeline.addOverlay(String(BuiltinPipeline::kStatsRole), fps.get(), desc, [fps](int width, int height, double ratio) {
            fps->setPixelRatio(ratio);
            fps->onSurfaceResized(width, height);
            return fps->boxViewport();
        });
        declared                  = declared && stats_declared;
    }
    return declared;
}

void BuiltinPipelineBuilder::reportBuildRefusal(const char8_t* code, String message, std::optional<DiagnosticLimit> limit) const
{
    // No engine, nobody to tell: build() answers null before a recipe runs, so this is the inactive branch rather than
    // a swallowed report (see engineProblem for the shape the diagnostic gate scans for).
    if (engine_ == nullptr) {
        return;
    }
    // The value is BUILT first and handed over as one value: the cause is named by this function's caller (the literal
    // at that call site), and the route only carries what was built (see DiagnosticsHandle::reportEngineProblem).
    const RenderDiagnostic diagnostic =
        detail::engineProblem(code, vn::graphics::DiagnosticCategory::UnsupportedRequest, std::move(message), String(), std::move(limit));
    engine_->reportDiagnostic(diagnostic);
}

BuiltinPipelineBuilder::OffscreenExtent BuiltinPipelineBuilder::offscreenExtent(const BuiltinPipelineDesc& request) const
{
    // THE REQUEST FIRST, THEN THE SURFACE, THEN A FIXED SIZE: a chain may be built before a surface exists, so the
    // last answer is a legal picture rather than nothing (the host's next resize() states the real size).
    OffscreenExtent extent{ request.offscreen_width, request.offscreen_height };
    if (extent.width <= 0 || extent.height <= 0) {
        extent.width  = engine_->areaWidth();
        extent.height = engine_->areaHeight();
    }
    if (extent.width <= 0 || extent.height <= 0) {
        extent.width  = 640;
        extent.height = 360;
    }
    return extent;
}

bool BuiltinPipelineBuilder::validateOffscreenShape(const OffscreenExtent& extent, std::uint32_t samples) const
{
    // NOTHING IS CLAIMED BEFORE A DEVICE EXISTS: `capabilities()` answers the neutral value (1 sample, a 1-pixel
    // extent) until there is one, and a build may legally run before a surface or a device is up (see offscreenExtent).
    if (engine_ == nullptr || engine_->device() == nullptr) {
        return true;
    }
    const Capabilities capabilities = engine_->capabilities();
    // A COUNT THIS DEVICE DOES NOT OFFER: refused here, once, naming the pair a host acts on - the alternative is a
    // chain whose picture target the device refuses on every frame (see vk.target.samples_above_limit for the same
    // condition one layer down, where it is the device's own answer).
    if (samples > capabilities.limits.max_samples) {
        reportBuildRefusal(u8"engine.recipe.samples_above_limit",
                           vn::format(u8"this picture was asked for {} samples per pixel, above what this device offers (up "
                                      u8"to {}; see Capabilities::limits.max_samples), so it was not built",
                                      samples, capabilities.limits.max_samples),
                           DiagnosticLimit{ samples, capabilities.limits.max_samples });
        return false;
    }
    // AN EXTENT ABOVE THE DEVICE'S CEILING: the same question as the count above, asked of the other term - one verb,
    // because a build that pre-checked one field and not the other would make the rule a property of the field.
    const int ceiling = static_cast<int>(capabilities.limits.max_target_extent);
    if (extent.width > ceiling || extent.height > ceiling) {
        const int widest = extent.width > extent.height ? extent.width : extent.height;
        reportBuildRefusal(u8"engine.recipe.extent_above_limit",
                           vn::format(u8"an off-screen target of this picture would be {} x {} pixels, above what this device "
                                      u8"builds (up to {} in either direction; see "
                                      u8"Capabilities::limits.max_target_extent), so it was not built",
                                      extent.width, extent.height, ceiling),
                           DiagnosticLimit{ static_cast<std::uint64_t>(widest), static_cast<std::uint64_t>(ceiling) });
        return false;
    }
    return true;
}

void BuiltinPipelineBuilder::reportRequestedShadows(const BuiltinPipelineDesc& request) const
{
    // A shadow is asked for by the LIGHT (Light::isCastingShadow + ShadowSettings) - that is where the request lives,
    // and it outlives any one pipeline. What this reports is the request the built-in chain did NOT honour, and it
    // has exactly FIVE reasons - counted apart, because "N lights cast nothing" cannot be told from a mistyped
    // setting:
    //
    //   1. the chain builds ONE map, so a SECOND caster has none (by design, see graphics-rendering.md N8);
    //   2. a POINT light cannot be put in that map at all: it needs six faces of one (backlog S6);
    //   3. the shading is the HOST'S (a Deferred request carrying its own lighting program): the map would be a pass
    //      nothing samples, so the first caster gets none;
    //   4. a caster of the TRANSPARENT scene: the map is rendered from the opaque content, so blended content is
    //      shadowed by it and cannot cast into it;
    //   5. a SPOT wider than a single perspective map covers (`kMaxSpotShadowConeDegrees`): the light stays at
    //      its full cone and simply casts no shadow.
    //
    // A report that fires whenever a request EXISTS - what this did while the deferred path already built the pass -
    // tells the host its picture is unshadowed while it is shadowed, which is worse than saying nothing.
    //
    // AND A PICTURE THAT SHOWS NO SHADOWS IS NOT A GAP: BuiltinPipelineDesc::shadows false is the host's answer to the
    // very request this would report, so a suppressed picture builds nothing and says nothing (see the field).
    if (!request.shadows) {
        return;
    }
    // THE COUNT IS PER SCENE, because the map is rendered from ONE of them: the shadow pass frames the OPAQUE content, so a
    // caster of the transparent scene is neither "a second caster" (there is no map for it at all) nor "a path that builds
    // none" (the path does build one) - it has a reason of its own below.
    // One count per scene, because the counters name different reasons: a content caster the map represents, one it
    // cannot represent, and one a single perspective map is too narrow to cover.
    const auto count = [](const Scene* scene, ShadowCasterCount& counts) {
        if (scene == nullptr) {
            return;
        }
        for (const auto& light : scene->lights()) {
            if (light == nullptr || !light->isEnabled() || !light->isCastingShadow()) {
                continue;
            }
            if (!spotConeFitsShadowMap(*light)) {
                ++counts.wide_spots;
            }
            else if (light->hasDirection()) {
                ++counts.representable;
            }
            else {
                ++counts.unrepresentable;
            }
        }
    };
    ShadowCasterCount content_count{};
    count(request.content.get(), content_count);
    // The transparent scene's casters are all one reason (the map is drawn from the opaque content), so a point light
    // there is counted with them rather than as the content's "no 2D map" case.
    ShadowCasterCount transparent_count{};
    count(request.transparent.get(), transparent_count);

    const std::size_t buildable       = content_count.representable;
    const std::size_t unrepresentable = content_count.unrepresentable;
    const std::size_t wide_spots      = content_count.wide_spots;
    const std::size_t blended         = transparent_count.total();

    // The integer goes in as ASCII digits, like every other message in the SDK.
    const auto report = [this](const std::string& message) { reportBuildRefusal(u8"engine.shadow.not_built", String::fromUtf8(message)); };

    if (buildable > shadows_built_) {
        const std::string unbuilt = std::to_string(buildable - shadows_built_);
        if (shadows_built_ == 0U) {
            report(unbuilt + " shadow-casting light(s) have no shadow pass: this picture supplies its own lighting"
                             " program, so a map it would not shade with was not built. See"
                             " .ai/design/graphics-rendering.md §2.7");
        }
        else {
            report(unbuilt + " shadow-casting light(s) are not built: this chain builds ONE shadow map, for the"
                             " first enabled directional or spot light of its content, so a second caster stays"
                             " unshadowed. See .ai/design/graphics-rendering.md §2.7 and §6 N8");
        }
    }
    if (unrepresentable > 0U) {
        const std::string points = std::to_string(unrepresentable);
        report(points + " shadow-casting point light(s) cast nothing in this chain: a point light's shadow is six faces"
                        " of one map, which this pipeline does not build (backlog S6). See"
                        " .ai/design/graphics-rendering.md §6 N8");
    }
    if (wide_spots > 0U) {
        const std::string spots = std::to_string(wide_spots);
        report(spots + " shadow-casting spot light(s) cast nothing: a single perspective shadow map covers up to "
                        + std::to_string(static_cast<int>(kMaxSpotShadowConeDegrees))
                        + " degrees, while the light still lights its full cone. See"
                          " .ai/design/graphics-rendering.md §2.7");
    }
    if (blended > 0U) {
        // THE FOURTH REASON, and it is its own: the map is rendered from the OPAQUE content, so a transparent scene's
        // caster is neither a second caster nor a missing path - it is outside the only thing the pass frames. Blended
        // content is still shadowed BY the map (both forward-only passes declare it); it just cannot cast into it, which
        // is also why the shadow pass records only the sort's opaque queue.
        const std::string others = std::to_string(blended);
        report(others + " shadow-casting light(s) of the transparent scene cast nothing: this chain's map is rendered from"
                        " its opaque content, so blended content is shadowed BY the map and does not cast INTO it."
                        " See .ai/design/graphics-rendering.md §2.7");
    }
}

namespace
{

/**
 * @brief Finds the light the built-in shadow pass is built for.
 *
 * Single caster per content, as the shadow design fixes it (graphics-rendering.md §2.7 / §6 N8): the
 * FIRST enabled, shadow-casting light of a casting kind is the one the pass is built for, and the rest
 * are reported as unbuilt by reportRequestedShadows().
 *
 * A PICTURE THAT SHOWS NO SHADOWS NOMINATES NOBODY (BuiltinPipelineDesc::shadows): the pass would have no reader, so
 * the flag is read HERE - the one place a caster is chosen - rather than at each of the two paths that call this.
 *
 * THE MODE IS NOT READ (`B4`): whether the map has a reader is a STYLE question (see ViewStyle), so a chain styled
 * Unlit keeps the map this chose and simply does not sample it - styling it back to Lit is a live override, and the
 * map it then shades with was never rebuilt.
 *
 * @param request The build's request (its content is scanned; its `shadows` flag decides whether at all).
 * @return A strong handle to the light that casts the shadow, or null when the content asks for none or the picture
 *         shows none: the shadow map states whose it is (RenderTarget::setShadowOf) and therefore holds it.
 */
sptr<const Light> shadowCaster(const BuiltinPipelineDesc& request)
{
    if (!request.shadows || request.content == nullptr) {
        return nullptr;
    }
    // WHETHER THE MAP HAS A READER IS A STYLE QUESTION, NOT A RECIPE ONE (`B4`): the pass exists because the recipe
    // says so, and a chain styled Unlit simply does not sample it. One consequence, stated rather than hidden: such a
    // chain renders the declared map for nothing until it is styled back to a lit mode.
    // The kinds that HAVE a pass today: a directional light gets an orthographic light camera, a spot a perspective
    // one taken from its cone. A POINT light has no pass yet (it needs six faces; see backlog S6) and is reported
    // rather than silently ignored.
    for (const auto& light : request.content->lights()) {
        if (light != nullptr && light->isEnabled() && light->isCastingShadow() && light->hasDirection()
            && spotConeFitsShadowMap(*light)) {
            return light; // a strong handle: the map holds its light (RenderTarget::setShadowOf)
        }
    }
    return nullptr;
}

} // namespace

sptr<RenderTarget>
BuiltinPipelineBuilder::buildShadowPass(PassChain& pipeline, const sptr<const Light>& shadow_light_owner, const BuiltinPipelineDesc& request)
{
    // The map keeps the light it belongs to alive (RenderTarget::setShadowOf): a retained target can
    // outlive the scene that built it, and a consumer reads the light through the map.
    const Light& shadow_light = *shadow_light_owner;
    const int    resolution   = static_cast<int>(shadow_light.shadowSettings().resolution);
    auto         shadow_map   = vn::make_shared<RenderTarget>();
    shadow_map->setName(u8"shadow_map");
    shadow_map->setSize(resolution > 0 ? resolution : 1024, resolution > 0 ? resolution : 1024);
    shadow_map->attachDepth(RenderTarget::DepthFormat::D24);
    // The shading samples it, so its depth must end in SHADER_READ_ONLY (a pass of it that
    // PRESERVED depth would revoke that, which is why the shadow pass clears instead).
    shadow_map->setDepthPromotion(true);

    auto light_camera = vn::make_shared<Camera>();
    // ONE derivation of the light camera: the pass renders through this camera and the target STATES its
    // view-projection, so the shading reads the same matrix instead of fitting a second one of its own (see
    // .ai/design/graphics-rendering.md §2.7). A directional light gets the orthographic fit, a spot the
    // perspective one taken from its cone - the shading does not care which, it maps through a matrix.
    // The map states what it IS, not who reads it: a consumer finds the shadow by asking the declared
    // targets whose shadow they are (RenderTarget::setShadowOf), so nothing is inferred from declaration
    // order and RenderPass stays a generic stage.
    shadow_map->setShadowOf(shadow_light_owner);
    const vn::geom::spatial::Aabbd shadow_bounds = request.content->boundingBox();
    // A CONTENT BOX NO MODEL CAN HAVE IS NAMED BEFORE THE LIGHT CAMERA IS BUILT: the matrix builders below throw
    // `std::invalid_argument` out of `Camera::lookAt` / `setOrthographic` once the extent is corrupt, and that message
    // cannot carry the numbers. The warning names the box, so a host log shows the extent that broke the build.
    if (shadowBoundsLookImplausible(shadow_bounds)) {
        engine_->reportDiagnostic(detail::engineProblem(
          u8"engine.shadow.bounds_implausible", vn::graphics::DiagnosticCategory::GeometryRejected,
          vn::format(u8"the shadow camera's content bounds ({}, {}, {}) .. ({}, {}, {}) are non-finite or beyond what a "
                     u8"light camera can frame: a vertex of the content is corrupt",
                     shadow_bounds.min().x, shadow_bounds.min().y, shadow_bounds.min().z, shadow_bounds.max().x,
                     shadow_bounds.max().y, shadow_bounds.max().z)));
    }
    shadow_map->setProducerViewProjection(shadow_light.type() == LightType::Spot ? spotShadowMatrix(shadow_light, shadow_bounds, *light_camera)
                                                                                 : directionalShadowMatrix(shadow_light, shadow_bounds, *light_camera));

    PassDesc desc;
    desc.name          = u8"shadow";
    desc.stage         = PassStage::Depth;
    desc.camera        = light_camera;
    desc.content             = request.content;
    // The recipe's content selection, on every pass that walks this content (see BuiltinPipelineDesc::layer_mask):
    // what the picture does not show does not cast either, which is the whole point of drawing one content
    // through several passes.
    desc.layer_mask          = request.layer_mask;
    desc.target        = Target::explicitTarget(shadow_map);
    // WHAT MAY OCCLUDE: only the content the sort leaves in its opaque queue (see PassSelection). A map records a
    // DISTANCE, so a surface whose coverage is a fraction of its fragment cannot be written into it - the depth of a
    // blended quad would shadow everything under the parts its colour only tints. The criterion is the sort's own, so
    // the queue, the blend state and "does this cast" are one answer; a Mask material still casts, and its cut-out
    // reaches the map through the alpha threshold the depth stage applies (graphics-rendering.md §2.7).
    desc.selection           = PassSelection::Opaque;
    // A DEPTH MAP HAS NO COLOUR ATTACHMENT, so the pass draws with the depth-only program instead of whatever each
    // drawable's own program is: the content program writes location 0, and a fragment output nobody can see is a
    // validation warning plus per-fragment shading work no one reads. The override is the pass's statement "everything
    // here writes depth and nothing else" (see BuiltinShaders::depthOnlyProgram), and it leaves the drawables - their
    // geometry, their variants, their matrices - untouched.
    desc.program = depthOnlyProgram();
    // Its only writer owns the hand-off: the pass that samples it declares this target as an input,
    // and the engine answers that from the passes that DREW into it. NO NAME is published - a consumer samples the map
    // it already holds (see ImageInput::byTarget) - so the claim is stated without a registry key.
    desc.output = Output::wholeTarget();
    pipeline.addPass(desc, String(BuiltinPipeline::kShadowRole));
    // It is built: reportRequestedShadows() is about what this pipeline did NOT build.
    ++shadows_built_;
    return shadow_map;
}

bool BuiltinPipelineBuilder::buildForwardPath(PassChain& pipeline, const BuiltinPipelineDesc& request)
{
    if (engine_ == nullptr || request.camera == nullptr) {
        return false;
    }
    // THE PICTURE'S SHAPE, decided before its rows: samples above 1 bake it off-screen and present it through a copy,
    // because a window's sample count belongs to the platform and its image set is not the chain's to rebuild (see
    // RenderTarget::setSamples). One target, one sample count - the passes below draw into it exactly as they draw
    // into the window otherwise.
    const std::uint32_t         samples = request.samples < 1U ? 1U : request.samples;
    sptr<RenderTarget> picture;
    if (samples > 1U) {
        // ASK THE DEVICE BEFORE ASKING IT TO BUILD: a shape the device cannot make is refused here, once, naming the
        // pair - the alternative is a chain whose picture target the device refuses on every frame (see
        // validateOffscreenShape, which asks the same question for every off-screen target a recipe bakes).
        const OffscreenExtent extent = offscreenExtent(request);
        if (!validateOffscreenShape(extent, samples)) {
            return false;
        }
        picture = vn::make_shared<RenderTarget>();
        picture->setName(u8"picture");
        picture->setSize(extent.width, extent.height);
        // LINEAR HALF-FLOAT, NOT RGBA8 (graphics-rendering.md 2.14): this picture is a LIT intermediate that survives an
        // off-screen hop, and linear light quantised to 8 bits bands in the dark end - the window's store encodes, this
        // one does not, so an 8-bit picture would make turning antialiasing ON a change of colour and not only of edges.
        picture->attachColor(RenderTarget::ColorFormat::RGBA16F);
        // Its OWN depth: this picture is a whole frame's drawing, and a G-buffer's depth belongs to another chain.
        picture->attachDepth(RenderTarget::DepthFormat::D24);
        // ... AND NOTHING READS IT: the copy below shows the resolved COLOUR, so the target declares its depth unread -
        // no depth picture is created, nothing is resolved at the end of a pass, and a device with colour
        // multisampling but no depth-resolve feature still draws this picture (see RenderTarget::setDepthPromotion).
        picture->setDepthPromotion(false);
        picture->setSamples(samples);
    }
    // A shadow-casting light in the content is honoured on this path too, through the SAME pass the
    // deferred path builds (one implementation, one light camera). The map STATES whose shadow it is and how
    // to read it (`RenderTarget::setShadowOf` + `setProducerViewProjection`), the backend resolves that from
    // the declared input and packs the block - the pass model itself has no shadow field (see
    // .ai/design/graphics-rendering.md §2.7).
    sptr<RenderTarget> shadow_map;
    if (sptr<const Light> shadow_light = shadowCaster(request); shadow_light != nullptr) {
        shadow_map = buildShadowPass(pipeline, shadow_light, request);
    }
    // The forward content pass IS the lit result, so it lives at the shading
    // stage; there is no separate geometry pass to place.
    PassDesc main_desc;
    main_desc.name       = u8"main";
    main_desc.stage      = PassStage::Shading;
    main_desc.camera     = request.camera;
    main_desc.content    = request.content;
    main_desc.layer_mask = request.layer_mask;
    if (picture != nullptr) {
        main_desc.target = Target::explicitTarget(picture);
    }
    if (shadow_map != nullptr) {
        main_desc.inputs = { ImageInput::byTarget(shadow_map) };
    }
    pipeline.addPass(main_desc, String(BuiltinPipeline::kMainRole));
    // THE BACKGROUND, when the request declares one: right after the shaded result and before any forward-only
    // content, so that content blends onto the sky instead of floating over an empty pixel (see backgroundPassDesc).
    // It draws into the picture (the window without one), against the depth the main pass just wrote.
    if (request.background.has_value()) {
        pipeline.addPass(backgroundPassDesc(request, picture, nullptr), String(BuiltinPipeline::kBackgroundRole));
    }
    // Optional transparent content: a depth-on pass stacked right after the
    // main content in the SAME render pass, so it occludes against the
    // opaque depth the main pass just wrote (see PassChain::addOwnedScene).
    if (request.transparent != nullptr) {
        pipeline.addPass(transparentPassDesc(request, picture, nullptr, shadow_map), String(BuiltinPipeline::kTransparentRole));
        // The chain owns the extra scene from here on (see PassChain::publishContent): the content the HOST owns is
        // the host's to publish, and this one has no other owner.
        pipeline.addOwnedScene(request.transparent);
    }
    if (picture == nullptr) {
        pipeline.setWindowPass(main_desc.name);
        return true;
    }
    // THE COPY THAT SHOWS IT: the window cannot be multisampled, so the picture's resolved colour reaches it through
    // one full-screen pass - the shape the Deferred recipe uses for its composite (the same program, the same
    // statement of camera / content / selection on the pass a `frameResult().query.view` / `query.snapshot` statement
    // describes).
    PassDesc present_desc = presentPassDesc(request, picture);
    pipeline.addPass(present_desc);
    pipeline.addTarget(String(BuiltinPipeline::kPictureTarget), std::move(picture));
    pipeline.setWindowPass(present_desc.name);
    // THE PICTURE IS WHAT DRAWS, the copy only shows it: a shading mode overrides the pass with geometry to shade
    // (PassChain::setShadingMode reaches picturePass(), not the copy).
    pipeline.setPicturePass(main_desc.name);
    return true;
}

PassDesc BuiltinPipelineBuilder::backgroundPassDesc(const BuiltinPipelineDesc&         request,
                                                    const sptr<RenderTarget>& target,
                                                    const sptr<RenderTarget>& depth_owner) const
{
    PassDesc desc;
    desc.name          = u8"skybox";
    desc.stage         = PassStage::Transparent;
    // BEFORE every other forward-only pass: the content that blends over the picture has to blend over the SKY, so
    // the background is the first thing among them (the stage states the placement, the order the order inside it).
    desc.order         = passStageOrder(PassStage::Transparent) - 1;
    desc.camera        = request.camera;
    desc.content       = background_scene_;
    // It keeps the picture the shading just wrote, and it writes no depth: the box's own state is where the test and
    // the missing write come from (see skyboxRenderState), and the policy clears neither attachment before it draws.
    desc.attachments   = AttachmentPolicy::drawOver();
    desc.state.depth   = DepthPolicy::TestOnly;
    // A background whose environment has not arrived draws nothing yet: the row and the scene stay, so the map can be
    // installed without re-registering the picture's passes (see BuiltinPipeline::setBackgroundMap).
    desc.enabled       = request.background.has_value() && request.background->map != nullptr;
    if (target != nullptr) {
        desc.target     = Target::explicitTarget(target);
        // The composite has no depth of its own (see DepthView): what this pass tests against is the G-buffer's - the
        // same edge the lighting pass and the transparent pass state.
        desc.depth_view = depthViewOf(depth_owner);
    }
    return desc;
}

PassDesc BuiltinPipelineBuilder::presentPassDesc(const BuiltinPipelineDesc& request, const sptr<RenderTarget>& source) const
{
    // THE PICTURE `frameResult().query.view` / `query.snapshot` DESCRIBE IS THE ONE THIS PASS SHOWS: the row states the
    // view camera, selection and content even though a fullscreen pass walks nothing, so a query against a baked or
    // multisampled picture aims at the content the picture showed. The copy program is the SDK's own
    // (BuiltinShaders::fullscreenCopyProgram), since the SDK's passes have no implicit shading (see PassDesc::program).
    PassDesc desc;
    desc.name       = u8"present";
    desc.stage      = PassStage::Present;
    desc.kind       = DrawKind::Fullscreen;
    desc.camera     = request.camera;
    desc.content    = request.content;
    desc.layer_mask = request.layer_mask;
    desc.program    = fullscreenCopyProgram();
    desc.inputs     = { ImageInput::byTarget(source) };
    return desc;
}

PassDesc BuiltinPipelineBuilder::transparentPassDesc(const BuiltinPipelineDesc& request,
                                                      const sptr<RenderTarget>&  target,
                                                      const sptr<RenderTarget>&  depth_owner,
                                                      const sptr<RenderTarget>&  shadow_map) const
{
    // TRANSLUCENT / OVERLAY CONTENT: depth-TESTS against the opaque depth the content pass wrote, does NOT write depth
    // (the standard alpha-blend rule) and clears nothing. The shadow map reaches this pass too, for the same reason it
    // reaches the opaque content: a pane standing in the scene's shadow is dimmed by the same map, and the block
    // switches itself off when the casting light is not one of THIS scene's.
    PassDesc desc;
    desc.name        = u8"forward_transparent";
    desc.stage       = PassStage::Transparent;
    desc.camera      = request.camera;
    desc.content     = request.transparent;
    desc.layer_mask  = request.layer_mask;
    if (target != nullptr) {
        desc.target = Target::explicitTarget(target);
    }
    desc.attachments = AttachmentPolicy::drawOver();
    desc.state.depth = DepthPolicy::TestOnly;
    if (depth_owner != nullptr) {
        // The composite has no depth of its own: what it tests against is the G-buffer's (see DepthView).
        desc.depth_view = depthViewOf(depth_owner);
    }
    if (shadow_map != nullptr) {
        desc.inputs = { ImageInput::byTarget(shadow_map) };
    }
    return desc;
}

PassDesc BuiltinPipelineBuilder::lightingPassDesc(const BuiltinPipelineDesc& request,
                                                   const sptr<RenderTarget>&  gbuffer,
                                                   const sptr<RenderTarget>&  shadow_map,
                                                   sptr<ShaderProgram>        program,
                                                   const sptr<RenderTarget>&  composite) const
{
    // THE PICTURE'S SELECTION IS STATED EVEN THOUGH A FULLSCREEN PASS WALKS NO CONTENT: the presenting pass is what
    // `frameResult().query.view` / `query.snapshot` describe, so a picture built for a layer mask must say so here or
    // a query against it would aim at every layer. It reads the WHOLE G-buffer (byTarget): a fullscreen program
    // receives every colour attachment of its source and picks by binding. THE MAP IS AN ORDINARY INPUT whose target
    // names its light and how to read it (RenderTarget::setShadowOf / setProducerViewProjection), so the plan has no
    // shadow field to fill. THE PICTURE'S EMPTY COLOUR IS THIS PASS' CLEAR: the lighting program writes nothing where
    // the G-buffer says no geometry was drawn, so an untouched pixel keeps this clear - the same declaration the
    // forward path's window pass clears to instead of a shader literal. The depth is the G-buffer's (see depth_view)
    // on the composite path, so the policy clears colour only.
    PassDesc desc;
    desc.name       = u8"deferred_lighting";
    desc.stage      = PassStage::Shading;
    desc.kind       = DrawKind::Fullscreen;
    desc.camera     = request.camera;
    desc.content    = request.content;
    desc.layer_mask = request.layer_mask;
    if (composite != nullptr) {
        desc.target = Target::explicitTarget(composite);
    }
    desc.inputs = { ImageInput::byTarget(gbuffer) };
    if (shadow_map != nullptr) {
        desc.inputs.push_back(ImageInput::byTarget(shadow_map));
    }
    desc.program     = std::move(program);
    desc.attachments = AttachmentPolicy::colorOnly();
    if (composite != nullptr) {
        desc.depth_view = depthViewOf(gbuffer);
    }
    return desc;
}

bool BuiltinPipelineBuilder::buildDeferredPath(PassChain& pipeline, const BuiltinPipelineDesc& request)
{
    if (engine_ == nullptr || request.camera == nullptr || request.content == nullptr) {
        return false;
    }
    // MULTISAMPLING IS NOT EXPRESSIBLE ON THIS PATH, so a request that asks for it is REFUSED instead of drawn at
    // another count: the geometry is rasterised ONCE into the G-buffer and the lighting pass is full-screen, so
    // resolving the G-buffer would average COMPUTED colours rather than shade per sample - the edges it smoothed
    // would be the G-buffer's, not the picture's (see BuiltinPipelineDesc::samples, backlog S9). The predicate is the
    // one a control asks to grey its button (`BuiltinPipeline::canSample`), not a second copy of the rule.
    if (!BuiltinPipeline::canSample(request.path, request.samples)) {
        reportBuildRefusal(u8"engine.recipe.samples_refused_on_deferred_path",
                           vn::format(u8"this picture was asked for {} samples per pixel, and the deferred path cannot draw "
                                      u8"them: geometry is rasterised once into the G-buffer and the lighting pass is "
                                      u8"full-screen, so a resolved G-buffer is not per-sample shading. Build it forward "
                                      u8"(ShadingPath::Forward) to multisample it (see BuiltinPipelineDesc::samples)",
                                      request.samples));
        return false;
    }
    // The light this pipeline must cast a shadow for, if any: the request lives on the LIGHT
    // (Light::isCastingShadow, with its own resolution/bias in ShadowSettings), because a light outlives
    // any one pipeline and a scene may be drawn by several. Single directional light per content,
    // as the shadow design fixes it (graphics-rendering.md §8).
    sptr<const Light> shadow_light = shadowCaster(request);

    // Programs default to the built-in temporary shaders so the preset works
    // out of the box; explicit programs in the options override them.
    sptr<ShaderProgram> gbuf_program  = request.gbuffer_program;
    sptr<ShaderProgram> light_program = request.lighting_program;
    if (gbuf_program == nullptr) {
        gbuf_program = defaultGbufferGeometryProgram();
    }
    if (light_program == nullptr) {
        // A shadow changes the SHADING, so it changes which program the lighting pass draws with
        // (the variant declares the map and its block; see BuiltinShaders::deferredLightProgram).
        light_program = shadow_light != nullptr ? shadowedDeferredLightProgram() : deferredLightProgram();
    }

    // G-buffer at the requested / current surface / default size - the ONE rule every off-screen target of a recipe
    // is built at (see offscreenExtent).
    const OffscreenExtent extent = offscreenExtent(request);
    const int             width  = extent.width;
    const int             height = extent.height;
    // THE SHAPE IS ASKED BEFORE IT IS BUILT (see validateOffscreenShape): the G-buffer and the composite are this
    // build's targets, so a device that cannot build them has to hear it from the build, not from a frame.
    if (!validateOffscreenShape(extent, 1U)) {
        return false;
    }

    // A host that supplied its own lighting program gets NO shadow pass: the shading is theirs, so
    // a shadow they do not shade would be a pass nobody reads. That gap is REPORTED — once, by
    // reportRequestedShadows() at the end of build(), which is also what covers the forward path:
    // reporting it here as well would say the same thing twice for one problem.
    sptr<RenderTarget> shadow_map;
    if (shadow_light != nullptr && request.lighting_program != nullptr) {
        shadow_light = nullptr;
    }
    if (shadow_light != nullptr) {
        shadow_map = buildShadowPass(pipeline, shadow_light, request);
    }

    // Canonical G-buffer (shared factory): base colour (0), the octahedral
    // shading normal with roughness / metallic beside it (1), emission with
    // occlusion in alpha (2), view position (3) and depth. The geometry
    // program must write exactly these outputs (shaders/vine_gbuffer.glsl
    // states the packing).
    auto gbuffer = defaultGbufferTarget(width, height);

    // G-buffer geometry pass (order < 0), publishing the target as "GBuffer".
    PassDesc gbuf_desc;
    gbuf_desc.name             = u8"gbuffer";
    gbuf_desc.stage            = PassStage::Geometry;
    gbuf_desc.camera                 = request.camera;
    gbuf_desc.content                = request.content;
    gbuf_desc.layer_mask             = request.layer_mask;
    gbuf_desc.target           = Target::explicitTarget(gbuffer);
    // The program is the SCENE pass' per-command override (`PassDesc::program`): the G-buffer pass must draw
    // through it, or every body falls back to its own (or the engine's forward) program, which writes ONE colour
    // output: the geometry lands in albedo while the normal / specular / position attachments keep their
    // transparent-black clear, so the lighting reads nothing and a PiP of either of those three is black.
    gbuf_desc.program = std::move(gbuf_program);
    // The same wire, declared at object level: this pass is the G-buffer's ONLY writer, so it owns the
    // hand-off and claims the whole target (one line instead of one per colour attachment - the
    // promise is shape-agnostic). The name is also the per-frame registry key (design §14), which is why
    // the claim is stated WITH it.
    gbuf_desc.output = Output::wholeTarget(u8"GBuffer");
    pipeline.addPass(gbuf_desc);

    // Fullscreen deferred lighting. With NO forward-only content it runs at order 0 as the WINDOW pass that presents
    // the view camera (so RenderControl / SceneView add no forward pass). With forward-only content - a background, a
    // transparent scene, or both - the lit result has to be baked off-screen with it, because that content TESTS
    // DEPTH and the depth it has to test against is the G-buffer's: the same program shades into a composite target
    // instead.
    const bool has_forward_only = request.transparent != nullptr || request.background.has_value();
    if (!has_forward_only) {
        PassDesc light_desc = lightingPassDesc(request, gbuffer, shadow_map, std::move(light_program), nullptr);
        pipeline.addPass(light_desc);

        pipeline.addTarget(String(BuiltinPipeline::kGBufferTarget), std::move(gbuffer));
        pipeline.setWindowPass(light_desc.name);
        return true;
    }

    // THE DEFERRED + FORWARD COMPOSITE: one off-screen composite target whose single render pass stacks the passes in
    // record order - fullscreen lighting (0) -> background (+1) -> forward transparent content (+2). It does NOT own a
    // depth buffer: its passes draw against the G-buffer's depth (a DepthView edge, stated by each pass that draws into
    // it), so the opaque scene is rasterised once and the forward-only content tests against that same depth. The
    // G-buffer's depth is therefore kept as an attachment (not promoted to a sampled texture) here.
    gbuffer->setDepthPromotion(false);
    auto composite = vn::make_shared<RenderTarget>();
    composite->setName(u8"composite");
    composite->setSize(width, height);
    // LINEAR HALF-FLOAT for the same reason the multisampled picture uses it (graphics-rendering.md 2.14): the lit
    // result is an INTERMEDIATE here - it survives a hop to the window - and 8-bit linear light bands in the dark end.
    composite->attachColor(RenderTarget::ColorFormat::RGBA16F);

    // Fullscreen deferred lighting (order 0) INTO the composite: a depth-off
    // program that overwrites every pixel with the lit opaque result.
    // The forward-only passes that stack over the lit result, in the order they are drawn.
    PassDesc lighting_writer = lightingPassDesc(request, gbuffer, shadow_map, std::move(light_program), composite);
    const String lighting_name = lighting_writer.name;
    std::vector<PassDesc> composite_writers;
    composite_writers.push_back(std::move(lighting_writer));
    // WHICH WRITER IS WHICH IS STATED, NOT GUESSED FROM AN INDEX THAT MAY NOT EXIST: the recipe registers two of these rows
    // under a role (a live map switch finds the background, a host finds the blended pass), and a sentinel is what keeps
    // "no background" from colliding with "the blended pass happened to land at the same index".
    constexpr std::size_t kNoWriter          = static_cast<std::size_t>(-1);
    std::size_t           background_writer  = kNoWriter;
    std::size_t           transparent_writer = kNoWriter;
    // The background first among them: what the transparent content blends over is the sky, not an empty pixel.
    if (request.background.has_value()) {
        background_writer = composite_writers.size();
        composite_writers.push_back(backgroundPassDesc(request, composite, gbuffer));
    }
    // Forward transparent / overlay content: depth-TESTS against the G-buffer depth the composite loaded (TestOnly -
    // it never writes depth, the standard translucent rule) and blends per material over the lit result.
    if (request.transparent != nullptr) {
        transparent_writer = composite_writers.size();
        composite_writers.push_back(transparentPassDesc(request, composite, gbuffer, shadow_map));
    }
    // The composite's LAST writer owns the hand-off (the passes above draw into the same target but promise nothing):
    // promising on two would be a collision report, and the collision report is exactly about two passes both claiming
    // to be the source of one image.
    composite_writers.back().output = Output::wholeTarget(u8"Composite");
    for (std::size_t index = 0; index < composite_writers.size(); ++index) {
        // The two rows a host addresses keep their role (the background's live map switch, the blended pass a host may
        // hide); the rest are the picture's own (see BuiltinPipeline's role constants).
        const String role = index == background_writer    ? String(BuiltinPipeline::kBackgroundRole)
                            : index == transparent_writer ? String(BuiltinPipeline::kTransparentRole)
                                                          : String();
        pipeline.addPass(composite_writers[index], role);
    }
    if (request.transparent != nullptr) {
        pipeline.addOwnedScene(request.transparent); // see PassChain::publishContent
    }

    // Present the baked composite to the window (order 2). Carrying the view
    // camera with a null render target is what makes it a window pass; a host
    // that built this pipeline declares it as the surface's presentation
    // (RenderArea::present), which is what keeps a default forward pass from
    // being added beside it. The HUD overlays (orders 10 / 30) stack above it.
    PassDesc present_desc = presentPassDesc(request, composite);
    pipeline.addPass(present_desc);

    pipeline.addTarget(String(BuiltinPipeline::kGBufferTarget), std::move(gbuffer));
    pipeline.addTarget(String(BuiltinPipeline::kCompositeTarget), std::move(composite));
    pipeline.setWindowPass(present_desc.name);
    // THE COPY PRESENTS THE LIGHTING RESULT; the lighting pass is the picture (it clears the empty pixels and states
    // their background, exactly as the forward main pass does). Naming it here keeps `picturePass()` - and therefore
    // the picture style's background statement - off the copy that only shows the composite.
    pipeline.setPicturePass(lighting_name);
    return true;
}

} // namespace detail

ChainOutcome BuiltinPipeline::setBackgroundMap(PassChain& chain, sptr<CubeMap> map)
{
    // THE MAP AND THE ENABLE ARE ONE ANSWER: the background is a SCENE of its own (see Backdrop), the pass that draws
    // it holds the visibility, and this is the one place that states both - so a chain can never sample an environment
    // it does not draw, or draw with none. A chain with no background answers through its own switch, which reports
    // the absent role once per episode: the same condition and the same sentence any role-keyed call gives.
    const sptr<RenderPass> pass     = chain.passByRole(String(kBackgroundRole));
    // THE OBJECT TYPE IS ASKED THROUGH THE SCENE META CHAIN (see graphics-architecture.md 2.24): the recipe's
    // private Backdrop is an Object-derived Scene, and a host's own scene under the same role is never one.
    auto* const backdrop = pass != nullptr ? vn::obj_cast<detail::Backdrop>(pass->content()) : nullptr;
    if (backdrop == nullptr) {
        if (pass == nullptr) {
            // The role is absent: this call's own switch reports the missing role once and changes nothing.
            (void)chain.setPassEnabled(String(kBackgroundRole), false);
        }
        // A row under the role that this recipe did not build is the host's pass: this call has no background to
        // switch, so it must not clear the row's enabled flag or replace its map. From this recipe's verb the
        // background is simply not stated; the commit's own outcomes below stay distinct.
        return ChainOutcome{ ChainOutcome::Status::NotStated };
    }
    // THE COMMIT COMES FIRST, THE MATERIAL AFTER IT: the map and the pass' enabled flag are one answer, so a
    // refused switch must leave both untouched (setting the material first would leave a map nobody draws or a draw
    // with no map while the caller was told nothing changed).
    const bool          draws   = map != nullptr;
    const ChainOutcome outcome = chain.setPassEnabled(String(kBackgroundRole), draws);
    if (!outcome.applied()) {
        return outcome;
    }
    backdrop->setEnvironment(std::move(map));
    return outcome;
}

sptr<PassChain> BuiltinPipeline::build(const sptr<RenderEngine>& engine, const BuiltinPipelineDesc& desc, PassScope scope)
{
    // THE RECIPE STATES, THE BUILD COMMITS ONCE: the builder assembles rows (overlays included), and ONE apply states
    // them as the SCOPE's rows - a whole plan, so a pass reading a name another pass of the chain publishes validates.
    // The plan's refusals are the build's answer (reported once, see PassChain::apply).
    sptr<PassChain> chain = detail::BuiltinPipelineBuilder(engine, scope).build(desc);
    if (chain == nullptr) {
        return nullptr;
    }
    if (!chain->apply().applied()) {
        return nullptr;
    }
    // A FRESH CHAIN IS LIT AND SHOWS ITS OVERLAYS: the shaded look is the request half's (ViewStyle), applied after
    // the build by whoever owns the picture, so the builder never has to know what a mode means (`B4`).
    return chain;
}

bool BuiltinPipeline::canExpress(ShadingPath path, ShadingMode mode) noexcept
{
    // THE PICTURE PASS IS THE PASS THAT WALKS GEOMETRY, and only the forward path builds one as its picture: the
    // deferred path's picture is the full-screen lighting result or its composite copy, and a full-screen pass carries
    // the absent override (Lit) and nothing else. A forward picture baked off-screen for multisampling still STATES
    // its content pass as the picture (see buildForwardPath / PassChain::setPicturePass).
    return mode == ShadingMode::Lit || path == ShadingPath::Forward;
}

bool BuiltinPipeline::canSample(ShadingPath path, std::uint32_t samples) noexcept
{
    // A DEFERRED PICTURE SHADES PER PIXEL, NOT PER SAMPLE: geometry is rasterised once into the G-buffer and the
    // lighting is one full-screen pass, so a resolved G-buffer would average computed colours. The refusal in
    // buildDeferredPath is this predicate's other door.
    return samples <= 1U || path == ShadingPath::Forward;
}

VN_GRAPHICS_NS_END
