#pragma once
#include "graphics_global.hpp"

#include <vine/String.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point3.hpp>

#include "RenderTarget.hpp"
#include "Viewport.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class Light;
class PassChain;
class Scene;
class ShaderProgram;

/** @brief Builds the default G-buffer geometry program (scene -> MRT).
 *
 * @details
 * - The canonical four outputs the Deferred preset's G-buffer declares: base colour (0), the view-space shading
 *   normal with roughness and metallic beside it (1), emission with occlusion (2) and the view position (3). The
 *   packing is shaders/vine_gbuffer.glsl; it matches the backend's per-material block and view-space light ABI.
 * - The program - and the GLSL it is built from - is owned by the SDK (see BuiltinShaders.hpp); callers may still
 *   override it through BuiltinPipelineDesc::gbuffer_program.
 *
 * @return The geometry program.
 */
[[nodiscard]] VN_GRAPHICS_API intrusive_ptr<ShaderProgram> defaultGbufferGeometryProgram();

/** @brief Builds the default deferred-lighting fragment program (fullscreen).
 *
 * @details
 * - Samples the G-buffer's four colour attachments (binding 0..3) and shades ambient plus up to `kMaxLights` typed
 *   lights (directional / point / spot, positions and directions in view space) from the light block at binding 6 -
 *   the same block the forward program reads, and the same BRDF (shaders/vine_brdf.glsl).
 * - The program - and the GLSL it is built from - is owned by the SDK (see BuiltinShaders.hpp); callers may still
 *   override it through BuiltinPipelineDesc::lighting_program.
 *
 * @return The lighting program (fragment stage only).
 */
[[nodiscard]] VN_GRAPHICS_API intrusive_ptr<ShaderProgram> defaultDeferredLightProgram();

/** @brief Builds the canonical G-buffer MRT target of the Deferred preset.
 *
 * @details
 * - Four colour attachments - base colour (RGBA16F), the octahedral normal with roughness / metallic (RGBA16F),
 *   emission + occlusion (RGBA16F, because emission is HDR), view position (RGBA16F) - plus depth (D24).
 *
 * @param width  Target width in pixels (<= 0 uses 640).
 * @param height Target height in pixels (<= 0 uses 360).
 * @return A fresh target with the canonical colour + depth attachments.
 */
[[nodiscard]] VN_GRAPHICS_API intrusive_ptr<RenderTarget> defaultGbufferTarget(int width, int height);

/** @brief The light camera a directional shadow is rendered with.
 *
 * @details
 * - One of the TWO light-camera derivations the built-in shadow pass uses: a directional light through this
 *   orthographic fit, a spot through @ref spotShadowMatrix's perspective one. A point light has neither (its shadow
 *   is six faces; backlog S6), so a chain built by BuiltinPipeline::build never casts one.
 * - Orthographic, looking along @p light's direction, framing @p bounds: the eye is pulled back past the box along
 *   the light, the window covers the box's diagonal (a sphere of that radius fits every orientation, so the fit does
 *   not have to know which way the light comes from), and the depth range reaches from in front of the box to well
 *   behind it.
 * - It has to be the ONLY one: the pass that renders the map draws through this camera, the target STATES its
 *   view-projection (RenderTarget::setProducerViewProjection), and the shading maps its fragments through that
 *   matrix. A second derivation anywhere is a second light camera that agrees only until one of them is touched.
 *
 * @param light  Directional light the map is rendered along (the light shines ALONG its direction, so the eye is
 *               pulled back against it).
 * @param bounds Content bounds the map must cover (a box with an inverted axis maps a unit sphere at the origin
 *               instead).
 * @param camera Receives the light camera (also usable as the shadow pass' camera).
 * @return The light camera's projection * view matrix.
 */
[[nodiscard]] VN_GRAPHICS_API vn::math::Mat4d directionalShadowMatrix(const Light& light, const vn::geom::spatial::Aabbd& bounds, Camera& camera);

/**
 * @brief The widest outer cone angle a single perspective shadow map covers (degrees).
 *
 * @details
 * - `spotShadowMatrix` widens the cone by a 2% margin and maps it with a perspective field of view of
 *   `2 * outer * 1.02`, which must stay below 180 degrees; 88 degrees gives 179.52. A wider spot is a valid
 *   light (the light domain reaches 90 degrees) and simply has no perspective shadow map: the built-in
 *   pipeline leaves it unshadowed and reports that instead of narrowing the light.
 */
inline constexpr double kMaxSpotShadowConeDegrees = 88.0;

/** @brief The light camera a SPOT shadow is rendered with.
 *
 * @details
 * - Perspective, from the light's POSITION along its direction, with the vertical field of view taken from the spot's
 *   OUTER cone angle (a small margin keeps the map edge off the cone edge, where the light is already zero). The map
 *   is square and the shadow pass draws the whole target, so the aspect is 1 and the horizontal cone matches.
 * - Near and far come from the content bounds PROJECTED onto the light axis (not from a fitted sphere): a spot has a
 *   position, so what matters is how far the content is from it.
 * - The same contract as @ref directionalShadowMatrix: the pass renders through this camera and the target STATES its
 *   view-projection, so the shading maps its fragments through the one matrix - never a second fit.
 *
 * @param light  Spot light the map is rendered from (its position is the eye, its direction the axis).
 * @param bounds Content bounds the map must cover.
 * @param camera Receives the light camera (also usable as the shadow pass' camera).
 * @return The light camera's projection * view matrix.
 * @throws std::invalid_argument when the spot's outer cone exceeds `kMaxSpotShadowConeDegrees` (the built-in pipeline
 *         leaves such a spot lit without a shadow map and reports it).
 */
[[nodiscard]] VN_GRAPHICS_API vn::math::Mat4d spotShadowMatrix(const Light& light, const vn::geom::spatial::Aabbd& bounds, Camera& camera);

/** @brief Recipe: declare an off-screen scene pass and a picture-in-picture full-screen pass on @p chain.
 *
 * @details
 * - TWO ROWS, ONE CHAIN: declares a Geometry-stage scene pass rendering into a @p rt_width x @p rt_height
 *   RenderTarget (publishing its colour as @p output_name) and a Preview-stage full-screen pass sampling that target
 *   into the @p pip sub-viewport. Both are DECLARATIONS on @p chain - not engine-scope rows and not a commit: the
 *   host commits the chain with PassChain::apply(), and dropping the chain removes the pair with it.
 * - THE PIP ROW IS ASKED FOR BY @p output_name: its chain role is the same name, so the host reads its declaration
 *   from `chain.pass(output_name)` and re-anchors it through PassChain::restate() (the chain's commit verb) once
 *   the surface size is known (see PassDesc::viewport).
 * - ALL OR NOTHING AT DECLARATION: the role-bearing PiP row is declared first; if the role already names another
 *   pass, nothing is declared and the recipe answers false. The source row has a non-empty name and no role, so it
 *   cannot be refused after the PiP row was taken.
 *
 * @param chain         Chain the two rows belong to; both leave with it when the chain is dropped.
 * @param camera        View camera both passes draw through (borrowed; each declaration holds its own reference).
 * @param content       Scene the preview pass draws (may be null: the pass then draws nothing).
 * @param output_name   Name the off-screen target is published under and the PiP pass is asked for by; must not be
 *                      empty.
 * @param rt_width      Off-screen target width.
 * @param rt_height     Off-screen target height.
 * @param color_format  Off-screen colour format.
 * @param depth_format  Off-screen depth format.
 * @param pip           PiP sub-viewport on the output surface (device px).
 * @return true when both rows are now this chain's; false when @p output_name is empty or already names another
 *         pass' role (in either case nothing is declared).
 */
[[nodiscard]] VN_GRAPHICS_API bool addOffscreenToScreen(PassChain&               chain,
                                                       Camera&                 camera,
                                                       intrusive_ptr<Scene>    content,
                                                       const String&           output_name,
                                                       int                     rt_width,
                                                       int                     rt_height,
                                                       RenderTarget::ColorFormat color_format,
                                                       RenderTarget::DepthFormat depth_format,
                                                       const Viewport&         pip);

VN_GRAPHICS_NS_END
