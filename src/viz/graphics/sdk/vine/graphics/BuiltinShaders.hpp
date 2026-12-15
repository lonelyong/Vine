#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/intrusive_ptr.hpp>

#include "RenderState.hpp"
#include "ShaderProgram.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @file BuiltinShaders.hpp
 * @brief The engine's built-in shading programs.
 *
 * @details
 * - The SDK owns the shading TEXT; a render backend owns how it is turned into a pipeline
 *   (compilation, the binding ABI, the pipeline states). Every program here is assembled from the
 *   GLSL in src/viz/graphics/shaders/, embedded at build time (see cmake/VineShaders.cmake) — so
 *   editing that file, and nothing else, is how the built-in shading changes.
 * - A PROGRAM IS THE ONLY WAY TO SELECT SHADING. There is no shading-model enum: "which shading" is
 *   answered by which program a drawable is shaded with — an explicit choice (DrawItem::program
 *   / StateNode::setProgram / Geometry::setProgram, or the engine's default content program), never an
 *   implicit lookup. Two
 *   built-in programs exist because they differ in the TEXT (one define), not because the engine has
 *   two "modes".
 * - A backend materialises whatever program it is handed; the SDK never compiles.
 * - ONE OBJECT PER TEXT, FOR THE PROCESS (backlog `T93`): every factory below answers the same handle on every call.
 *   A backend keys its compiled-program cache by the program's description, and a description belongs to one object
 *   per (identity, revision) - so a factory that built a new object per call made every chain build and every
 *   shading-mode switch compile identical text again. Treat the answer as IMMUTABLE: a chain, an engine and every
 *   thread of the process share it.
 * - A program is NAMED AFTER THE FILE IT IS BUILT FROM: `builtin_forward.vert` / `builtin_forward.frag`
 *   make the program `builtin_forward`, and a file that serves more than one program adds the
 *   difference as a suffix (`builtin_forward_flat`, `builtin_deferred_lighting_shadowed`). A
 *   diagnostic that names a program therefore names the GLSL to go and read, and the name rule is the
 *   same one the files follow (see cmake/VineShaders.cmake).
 * - EVERY PROGRAM COMPUTES IN LINEAR LIGHT (the colour-space contract, D3 in the graphics design
 *   log): lights, materials and the values read from a `*Srgb` texture are all linear, and no program
 *   applies a gamma of its own. The encode for display happens in the window's surface format, in
 *   hardware, on write — so a program that "looks dark" is never fixed by a `pow()` here.
 */

/**
 * @brief The built-in scene-shading program: lit, with the material's PBR factors.
 *
 * @details
 * - Reads the engine's ABI: positions/normals (+ optional colour and texture), the material block (base colour,
 *   metallic, roughness), the per-view lights and the per-drawable block (see ShaderAbi.hpp; the light block is in
 *   LightAbi.hpp).
 * - The G-buffer and this program read the SAME factors and derive the same diffuse/reflectance split, so the two
 *   paths agree on what a material is at every step of the material work (graphics-material.md §9.2).
 *
 * @return The vertex + fragment program: ONE object per text, shared for the process (see the type's note).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> forwardProgram();

/**
 * @brief The built-in scene-shading program with the per-FACE normal instead of the vertex normal.
 *
 * @details
 * - The SAME stages and the SAME lighting as forwardProgram() — ambient, the directional lights and
 *   the specular term are all still evaluated — with one difference: the fragment stage derives the
 *   normal from the screen-space derivatives of the view position (`cross(dFdy, dFdx)`), so every
 *   fragment of a triangle shades with one normal and the surface reads faceted. The vertex normal
 *   channel is then not read at all (geometry with no authored normals shades the same as geometry
 *   with them).
 * - NOT unlit: turning the lights off still darkens it, and two faces at different angles still shade
 *   differently — flat says WHERE the normal comes from, not whether lighting happens.
 *
 * @return The vertex + fragment program: ONE object per text, shared for the process (see the type's note).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> flatForwardProgram();

/**
 * @brief The built-in UNLIT program: the surface colour, with no light term at all.
 *
 * @details
 * - The same stages as forwardProgram(), and the same material / diffuse map / vertex colour inputs —
 *   what changes is where shading STOPS: the fragment stage writes material.base_color.rgb (modulated by
 *   the diffuse map and the vertex colour, exactly as the lit program would) with the drawable's
 *   opacity, and returns before the ambient term, the directional lights and the specular highlight.
 * - It exists to answer a question a viewer gets asked constantly - "is this the shape or the
 *   shading?" - and to show a data-driven preview's authored colour as it was written, with nothing
 *   invented on top.
 *
 * @return The vertex + fragment program: ONE object per text, shared for the process (see the type's note).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> unlitForwardProgram();

/**
 * @brief The built-in NORMALS program: the view-space normal as the pixel colour.
 *
 * @details
 * - The same stages again; the fragment stage writes `normalize(n) * 0.5 + 0.5` with alpha 1 and
 *   returns before any lighting, which is the readout every 3D tool carries: it says which way each
 *   surface faces (blue = towards the camera) with no light involved, so a normal that is missing,
 *   zero, inside out or per-face where it should be per-vertex is visible at a glance instead of being
 *   inferred from shading.
 * - The normal it writes is the one the LIT path would shade with, so a VN_FLAT combination
 *   (per-face derivatives) reads the same facets this program's smooth form hides - see the fragment
 *   source.
 *
 * @return The vertex + fragment program: ONE object per text, shared for the process (see the type's note).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> normalsForwardProgram();

/**
 * @brief The built-in DEPTH-ONLY program: the content's own vertex stage, and a fragment stage with no output that
 *        applies the material's alpha rule.
 *
 * @details
 * - It exists for passes whose target has no colour attachment at all (the shadow map): such a pass must still
 *   name a fragment stage (a pipeline that rasterises cannot omit it), and the only honest one writes nothing. A
 *   stage that goes on writing location 0 there draws with a text that disagrees with the pass - every validation
 *   layer that checks fragment outputs says so, and the per-fragment shading it does is work nobody reads.
 * - IT STILL READ A MATERIAL, because a depth map has to state what the picture states: a `Mask` material's alpha
 *   cuts a silhouette out of a quad, and a depth pass that ignored it would record the whole quad (Review 18 Y7: the
 *   leaf's shadow was a rectangle). The fragment calls the same coverage rule the forward and G-buffer stages call
 *   (`vine_alpha.glsl`), so picture and shadow cut one silhouette; the block and the base slot are already in the
 *   content set, so this costs no binding, no ABI byte and no second program. Only a textured `Mask` caster pays a
 *   fetch per depth texel - `Opaque` content settles the coverage before it.
 * - THE VERTEX STAGE IS `builtin_forward.vert`, deliberately: same push constants, same instancing, same position
 *   expression, so a depth pass and a colour pass of one triangle cannot disagree about where it is. The price is
 *   that the stage still transforms a normal the fragment ignores; the alternative - a position-only stage - would
 *   declare an INPUT SET the geometry is not required to carry, which is an error (not a warning) for every geometry
 *   that has no normals, so it would trade a quiet pass for a broken one.
 * - The per-drawable variants (textured / vertex colour / instanced) still apply: they are the content's, and this
 *   program's vertex stage is the same text those variants are written against. The fragment stage names the same
 *   texcoord the vertex stage interpolates, so a Mask caster's cut-out follows the material's own map.
 *
 * @return The vertex + fragment program: ONE object per text, shared for the process (see the type's note).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> depthOnlyProgram();

/**
 * @brief The built-in G-buffer geometry program (scene -> MRT) of the Deferred preset.
 *
 * @return The vertex + fragment program.
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> gbufferGeometryProgram();

/**
 * @brief The built-in BACKGROUND (sky) program: an UNLIT cube-map lookup by direction, at the far plane.
 *
 * @details
 * - Draw a direction box with a texcoord channel that carries a direction per vertex (see Geometry::setTexcoords3)
 *   and the material's texture as the map: every ray leaves through exactly one face and samples the sky in the
 *   direction it is heading. Nothing is lit - a sky is not a surface the scene's sun lights, it is the thing the sun
 *   is in - so this program declares no material or lights block and the map IS the colour.
 * - IT ALSO OWNS THE BACKGROUND'S DEPTH CONTRACT, and this is why a sky is not just "a box with an unlit program"
 *   (see .ai/design/graphics-rendering.md §2.15):
 *   - the vertex stage removes the camera's TRANSLATION from `view * model`, so the box is centred on the eye wherever
 *     the eye is - neither its radius nor the camera's far plane has to agree with anything, and a camera that leaves
 *     the authored box still sees the sky from the inside;
 *   - it writes the FAR PLANE as clip z (kFarClipZ in ShaderAbi.hpp), so a sky fragment holds exactly the depth an
 *     empty pixel holds: the depth test passes only where the picture wrote nothing, and the sky can never occlude
 *     content however large the scene is;
 *   - it scales the box to the window for an ORTHOGRAPHIC projection (parallel rays need lateral coverage) and leaves
 *     a perspective one alone.
 * - IT IS ONLY CORRECT WITH skyboxRenderState()'s state: depth test on, depth write OFF, `LessEqual`, and
 *   `CullMode::Front`. Culling is not an optimisation here - both shells of the box sit at the far plane, so the depth
 *   test cannot choose between them, and under an orthographic projection (where nothing is clipped by `w`) keeping
 *   the near shell would sample the hemisphere facing AWAY from the eye.
 * - The sampler KIND follows the texcoord channel's width, exactly like the engine's own content stages (three
 *   scalars: a cube map; two: a 2-D map), which is what keeps a material of the wrong kind from becoming an unbindable
 *   descriptor. The returned program therefore names BOTH kinds in its import pragma (VN_TEXCOORD_UV / VN_TEXCOORD_CUBE)
 *   and samples the pair when neither is set - which is the shape its PROGRAM-LEVEL compile gets (a stage set is built
 *   once with no defines) and the shape a mis-widthed channel takes. A backend that binds the sampler kind to the
 *   texcoord width keeps it honest by setting exactly one of the two, and one that sets neither still gets a program
 *   whose sampler matches the coordinates its data carries.
 *
 * @note
 * - The chain that declares a background (`BuiltinPipelineDesc::background`) builds the box, the material and the pass, and
 *   states this program and this state itself - a host only reaches for the pair when it draws its own background.
 *
 * @return The vertex + fragment program: ONE object per text, shared for the process (see the type's note).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> skyboxProgram();

/**
 * @brief The render state a background is drawn with: the other half of skyboxProgram()'s contract.
 *
 * @details
 * - Depth TEST on, depth WRITE off, `LessEqual`, and `CullMode::Front`; everything else is left unset so the content's
 *   own word (and then the defaults) still decides.
 * - It is a state and not three notes in a header because the two halves cannot be separated: the program writes the
 *   far plane, so a sky that wrote depth would stamp the far plane over every pixel it covers, and a sky that kept the
 *   near shell would sample the environment backwards under an orthographic camera. A host that applies one half and
 *   not the other gets a picture that looks right from one camera and wrong from the next.
 * - `LessEqual` (and not `Less`) because the sky's depth is exactly the cleared value: the test has to accept
 *   "equally far", which is what "nothing was drawn here" means.
 *
 * @return The state to fold onto the background's content: `StateNode::setDepth` and `StateNode::setCullMode` from its
 *         two items (RenderState::merge folds it onto a block a host already authors).
 */
[[nodiscard]] VN_GRAPHICS_API RenderState skyboxRenderState();

/**
 * @brief The built-in fullscreen-triangle VERTEX program every fullscreen FRAGMENT stage is written against.
 *
 * @details
 * - This is the interface a fullscreen fragment stage compiles against, whether it is one of the SDK's
 *   (deferredLightProgram / fullscreenCopyProgram) or the host's own:
 *   - the fragment stage declares `layout(location = 0) in vec2 vn_uv;`, spanning [0, 1] over the
 *     destination rectangle with (0, 0) at the TOP-LEFT of the source image AS THE READ-BACK API
 *     RETURNS IT — a copy samples it directly, with no Y flip;
 *   - it declares its own outputs (`layout(location = 0) out vec4 vn_out_color;`);
 *   - source textures arrive at binding 0..N-1 (see PassDesc::program);
 *   - there is no vertex buffer and no vertex-side push constant: the triangle is three vertices
 *     generated from gl_VertexIndex.
 * - The engine owns this text (a full-screen triangle is what every fullscreen picture in the engine
 *   has been sampled through since long before it was written down here). A backend may use its own
 *   vertex stage instead, but it has to provide THIS interface — the fragment stages cannot tell.
 *
 * @return The vertex program (one object per process; a backend composes it with a fragment stage).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> fullscreenVertexProgram();

/**
 * @brief Which channels a fullscreen copy writes.
 *
 * @details
 * - `All` is the plain copy: the source texel as it is, which is what a colour attachment wants.
 * - `Alpha` shows the texel's alpha as a grey picture. It exists for the attachments whose per-pixel
 *   content RIDES THERE while their rgb is usually zero - a G-buffer's emission + occlusion row is the
 *   case: emission is HDR and a scene without emitters leaves it black, so a plain copy of that row is an
 *   empty tile that reads as "the pass wrote nothing". Its alpha, on the other hand, is the occlusion
 *   (1 = unoccluded) and therefore also the row's write evidence (the clear leaves 0).
 */
enum class FullscreenCopyChannels : std::uint8_t
{
    All,   // The whole texel, rgba - the plain copy.
    Alpha, // Its alpha, as grey - for a row whose content rides in that channel.
};

/**
 * @brief The built-in plain fullscreen copy: one colour attachment of the source, sampled 1:1.
 *
 * @details
 * - The text behind what a bare full-screen pass used to get implicitly — now a program the host NAMES, so a
 *   copy that wants different filtering, a colour transform or a tonemap is a different program rather
 *   than a backend setting (see PassDesc::program).
 * - The BINDING is the attachment: @p attachment is written into the fragment stage as its sampler's
 *   binding, which is how the fullscreen program ABI says "the source's attachment N". Use 0 for the
 *   common copy of a target's first colour attachment.
 *
 * @param attachment Colour attachment of the source to sample (binding index in the generated text).
 * @param channels   Which channels of it are written (see FullscreenCopyChannels).
 * @return The fragment program: one object per (attachment, channels), shared for the process (see
 *         fullscreenVertexProgram for the vertex stage).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> fullscreenCopyProgram(int attachment = 0, FullscreenCopyChannels channels = FullscreenCopyChannels::All);

/**
 * @brief The built-in fullscreen deferred-lighting program.
 *
 * @details
 * - Reads a G-buffer's four colour attachments by binding (base colour / the shading normal with
 *   roughness and metallic / emission with occlusion / view position - see shaders/vine_gbuffer.glsl)
 *   and the pass camera's lights; see fullscreenVertexProgram for the fragment-stage
 *   interface it shares with every other fullscreen program. It declares neither a shadow map nor a
 *   shadow block, so the pass that draws it must provide neither — use shadowedDeferredLightProgram()
 *   for the variant that consumes one.
 *
 * @return The fragment program (see fullscreenVertexProgram for the vertex stage).
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> deferredLightProgram();

/**
 * @brief The deferred lighting program that also shades a shadow map.
 *
 * @details
 * - The same program with the shadow ABI added: it declares the map at binding 7 and its
 *   `VineShadowBlock` at binding 8 - the pair the full-screen ABI reserves after its five sampler
 *   bindings (0..4) and the lights (6), and a pipeline that asks for it must declare that map as an
 *   input of the lighting pass. It scales each light's diffuse term by the map. A NAMED variant rather
 *   than a boolean argument, because the two programs have different interfaces: whoever calls this one
 *   owes the map (see Light::isCastingShadow for the pipeline rule that decides between them).
 *
 * @return The fragment program, or null when the source no longer carries the markers the shadowed
 *         variant is built from.
 */
VN_GRAPHICS_API intrusive_ptr<ShaderProgram> shadowedDeferredLightProgram();

VN_GRAPHICS_NS_END
