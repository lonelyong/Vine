#pragma once
#include "graphics_global.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

VN_GRAPHICS_NS_BEGIN

/**
 * @brief Canonical vertex attributes the built-in shading consumes.
 *
 * @details
 * - This is the L1 (backend-neutral) half of the shader ABI: a backend maps a role to its own binding spelling — a
 *   binding name, a D3D semantic, a GL attribute index — while the SHADER declares the attribute at the
 *   location attributeLocation() returns. See .ai/design/graphics-rendering.md 4.3.
 * - A caller-provided attribute (a forwarded custom channel) is not in this enum: it keeps its SOURCE location as its
 *   shader location (>= 3, never the reserved texcoord slot 8 and never the four instance-matrix columns 12-15), which
 *   is what lets a program address its own attributes without the engine renumbering them.
 * - The instance matrix is ONE role with four consecutive locations: the vertex stage declares it as a `mat4`, and
 *   a backend that declares one attribute per column walks `instanceMatrixLocation(0..3)`.
 */
enum class VertexAttribute : std::uint8_t
{
    Position,      // Object-space position (the only required attribute).
    Normal,        // Shading normal: the smooth stages read it; none is derived when the geometry authors none.
    Color,         // Optional per-vertex colour (only when the shader's defines ask for it).
    TexCoord0,     // Optional texture coordinate (only when the shader's defines ask for it).
    InstanceModel, // One instance's local model matrix (four consecutive locations).
};

/** @brief The number of shader locations one instance matrix occupies. */
constexpr std::uint32_t kInstanceMatrixColumns = 4u;

/** @brief The number of scalars in one instance matrix (a column-major mat4). */
constexpr std::uint32_t kInstanceMatrixComponents = kInstanceMatrixColumns * 4u;

/**
 * @brief Shader location of a canonical attribute.
 *
 * @details
 * - The values are the engine's ABI, not a free choice: 8 is the reserved texcoord slot and 12-15 are the instance
 *   matrix, deliberately not the next numbers after the custom-channel range, so a forwarded custom channel (which
 *   reuses its source location) cannot collide with a canonical one.
 * - Changing a value here changes what the built-in shaders must declare, so the two move together — a unit test pins
 *   that agreement.
 *
 * @param attribute Attribute role.
 * @return Shader location the role is declared at.
 */
constexpr std::uint32_t attributeLocation(VertexAttribute attribute) noexcept
{
    switch (attribute) {
    case VertexAttribute::Position: return 0u;
    case VertexAttribute::Normal: return 1u;
    case VertexAttribute::Color: return 2u;
    case VertexAttribute::TexCoord0: return 8u;
    case VertexAttribute::InstanceModel: return 12u;
    }
    return 0u;
}

/**
 * @brief Gets the shader location of one instance-matrix column.
 *
 * @details
 * - The four columns are CONSECUTIVE in the ABI, and the vertex stage declares them as one `mat4`; a
 *   backend that declares one attribute per column starts at the first and adds the column offset.
 *
 * @param column Column in [0, kInstanceMatrixColumns).
 * @return Shader location the column is declared at.
 */
constexpr std::uint32_t instanceMatrixLocation(std::uint32_t column) noexcept
{
    return attributeLocation(VertexAttribute::InstanceModel) + column;
}

/**
 * @brief Whether @p location is one of the canonical attributes.
 *
 * @details
 * - The check every consumer needs when it walks a geometry's channels and asks "is this one of the engine's own, or
 *   a forwarded custom one?".
 * - Asking it HERE is what keeps the answer in step with attributeLocation(): a range test (`location <= 2`) or a
 *   list of literals would be a second copy of the ABI, and the reserved texcoord slot is exactly the value a range
 *   test gets wrong.
 *
 * @param location Shader location to classify.
 * @return true when it is a canonical attribute's location.
 */
constexpr bool isCanonicalAttributeLocation(std::uint32_t location) noexcept
{
    if (location >= attributeLocation(VertexAttribute::InstanceModel) && location < attributeLocation(VertexAttribute::InstanceModel) + kInstanceMatrixColumns)
    {
        return true; // the four instance-matrix columns
    }
    return location == attributeLocation(VertexAttribute::Position) || location == attributeLocation(VertexAttribute::Normal) ||
           location == attributeLocation(VertexAttribute::Color) || location == attributeLocation(VertexAttribute::TexCoord0);
}

/**
 * @brief The 128-byte push range a content draw hands its program: the view data a host-authored stage may rely on.
 *
 * @details
 * - THIS IS THE HOST-PROGRAM CONTRACT (ADR-2026-11-26-host-program-contract-is-the-push-range.md): a program a HOST
 *   supplies receives, per content draw, exactly these two matrices - and what it may assume is stated here, in the
 *   SDK beside the layout, not in one backend's private header.
 * - `projection` is the PASS' projection FOLDED INTO THE DEVICE'S CLIP CONVENTION at the one boundary the backend owns
 *   (Vulkan: y down and reverse-Z, the near plane at 1). It is NOT `Camera::projectionMatrix()`, which stays in the
 *   SDK's own convention (see Camera) and is what the culling and the CPU-side queries read. A stage that writes
 *   `gl_Position = projection * model_view * vec4(position, 1)` therefore produces the device's picture; a stage that
 *   wants the SDK's clip space (an unflipped depth reconstruction, a hand-rolled projection) has no channel for it
 *   today.
 * - `model_view` is `view * model` for THIS drawable. The model matrix is already folded in, so the range carries no
 *   separate model matrix, no normal matrix, no camera position and no time: a host stage that needs them cannot ask
 *   THIS ABI. The world model is the one such value with a home elsewhere - `VineDrawBlock::model` (set 1, binding 0),
 *   which a host stage that declares the block reads; the range never does (see the ADR for what a block-reading
 *   program costs).
 * - A FULL-SCREEN draw receives NO push range: its stages read the pass' inputs as bindings and draw a rectangle.
 * - Column-major, like every matrix in this ABI and in the math module. The size is a DEVICE limit: 128 bytes is
 *   inside Vulkan's guaranteed minimum push-constant size, which is why the contract is two matrices.
 */
struct alignas(16) VinePushRange {
    std::array<float, 16> projection{}; // View -> device clip, column-major (see the fold note above).
    std::array<float, 16> model_view{}; // World -> view for this drawable, column-major.
};

/**
 * @brief The 128-byte push range a BATCH content draw hands its batch program: the view facts shared by every record.
 *
 * @details
 * - IT IS THE BATCH ABI'S PACKET CONSTANT: in the batch path the per-draw values (`VineDrawBlock`) travel in the
 *   set 1 binding 0 storage buffer (`VineDrawRecords`, indexed by `gl_InstanceIndex`), because push constants and
 *   dynamic descriptor offsets are command-buffer state and cannot vary inside one indirect draw.
 * - `clip_from_world` is the pass' projection folded into the device's clip convention (`foldToDeviceClip`) TIMES the
 *   packet's `view`: the built-in batch vertex stages compute `clip_from_world * (record.model * position)` and
 *   `view * (record.model * position)` for the view position, so the record still states only the placement.
 * - `view` lets a host batch stage reconstruct `view * record.model` from `VineDrawRecords[gl_InstanceIndex].model`.
 * - Same 128-byte size and 16-byte alignment as `VinePushRange`: Vulkan guarantees 128 bytes of push constants, so no
 *   device limit has to be queried.
 * - Column-major, like every matrix in this ABI.
 */
struct alignas(16) VineBatchView {
    std::array<float, 16> clip_from_world{}; // Folded projection * view, column-major.
    std::array<float, 16> view{};            // World -> view, column-major.
};

/**
 * @brief The clip-space z of the FAR plane in the convention `VinePushRange::projection` produces.
 *
 * @details
 * - The device clip space is reverse-Z: the near plane is 1 and the far plane is 0, and a target's depth is cleared to
 *   this value, so "as far as the frame can express" and "what an empty pixel holds" are one number.
 * - A stage that wants a fragment BEHIND every surface writes this z and keeps its own `w`: the perspective divide then
 *   yields exactly the cleared depth, the depth test passes only where nothing wrote a nearer one, and the geometry's
 *   own distance (and therefore the far plane, or the size of a box around the eye) stops being part of the picture.
 * - It is a constant of the ABI and not of one backend: every backend folds into this ONE convention, because the
 *   built-in shading text (which a host also writes against) is shared and a backend that folded elsewhere would need
 *   a second text. `builtin_skybox.vert` is the one stage that depends on the value - see skyboxProgram.
 */
inline constexpr float kFarClipZ = 0.0F;

/**
 * @brief Per-draw data block the built-in shading reads (L1 shape).
 *
 * @details
 * - `model` is the drawable's object -> world matrix (column-major), and it is THE ONE PLACE THE WORLD MODEL IS
 *   PUBLISHED: the push range carries `view * model` and no separate model matrix (see VinePushRange), so a host stage
 *   that needs the world matrix declares this block and reads `vn_draw.model`. The backend packs it for every
 *   recorded command (`packDrawBlock`).
 * - NO BUILT-IN STAGE READS `model`. The built-in vertex stages need the push range's `model_view` and
 *   the normal matrix below; the member is the host-facing half the block publishes. It is packed for every draw
 *   either way - removing it is a decision for the batch that changes this block's shape (an ABI change), not a
 *   per-frame saving invented here.
 * - `params.x` is the drawable's effective opacity (the ONE transparency channel, see BlendState) and `params.y` is
 *   the point size in framebuffer pixels (the resolved state item whose destination is this block - see
 *   RenderState::pointSize; the content vertex stages write it to `gl_PointSize`, and 1.0 means nobody authored one).
 *   `z` and `w` stay reserved for the user parameter slot (P10: material overrides / user parameters); until then
 *   they pack as zero.
 * - `normal` is the draw placement's NORMAL MATRIX, `transpose(inverse(mat3(view * model)))` in view space, packed
 *   once per draw by `packDrawBlock` (graphics-shader-params.md 2.9, ADR-2026-12-21): std140 `mat3` is three 16-byte
 *   columns, so column `c`, row `r` sits at `c * 4 + r` and lane 3 of each column is padding written as zero. The
 *   content vertex stages read it through `vine_normal.glsl` as one `mat3 * vec3`; an INSTANCED draw composes the
 *   per-instance factor in the vertex stage from `vn_InstanceModel`, because an instance matrix is per-instance
 *   vertex data and never reaches the per-draw packing. A zero determinant leaves the raw upper 3x3 in `normal`
 *   (`Matrix3x3::inverted()`'s answer), so a collapsed placement stays deterministic.
 */
struct alignas(16) VineDrawBlock {
    std::array<float, 16> model{};  // Object -> world (column-major mat4).
    std::array<float, 4>  params{}; // x = opacity, y = point size (px), z/w = user slot (reserved).
    std::array<float, 12> normal{}; // transpose(inverse(mat3(view*model))) as 3 std140 columns; lane 3 of each is zero.
};

/**
 * @brief Shift of the two-bit alpha mode inside VineMaterialBlock::flags (bits 8-9).
 *
 * @details
 * - The value is the ABI's, not a backend's: the packer shifts `AlphaMode`'s ordinal by it and the GLSL side
 *   shifts back, so the two spellings cannot drift apart.
 */
constexpr std::uint32_t kMaterialAlphaModeShift = 8u;

/**
 * @brief Bits of VineMaterialBlock::flags that report one texture slot's presence (bits 0-4).
 *
 * @details
 * - The order is `TextureSlot`'s: base colour, metallic-roughness, normal, occlusion, emissive. A set bit means
 *   the slot carries a map; the shader samples it instead of that slot's constant fallback.
 * - A slot that exists takes the same program VARIANT as any other (the binary `VN_TEXTURED`, see
 *   graphics-material.md §2.5): these bits short-circuit per slot at run time, they do not select a pipeline.
 */
constexpr std::uint32_t kMaterialFlagBaseColor         = 1u << 0u;
constexpr std::uint32_t kMaterialFlagMetallicRoughness = 1u << 1u;
constexpr std::uint32_t kMaterialFlagNormal            = 1u << 2u;
constexpr std::uint32_t kMaterialFlagOcclusion         = 1u << 3u;
constexpr std::uint32_t kMaterialFlagEmissive          = 1u << 4u;

/**
 * @brief Per-material data block the built-in shading reads (L1 shape).
 *
 * @details
 * - The engine's material ABI: a backend fills this from vn::graphics::Material and binds it at the shader's material
 *   binding.
 * - Field order and std140 offsets are the contract (see the GLSL `VineMaterialBlock` in the SDK's
 *   `shaders/vine_params.glsl`, the ONE declaration of the parameter blocks), so the two sides cannot drift: a member
 *   added here without the GLSL fails the static_asserts below or the structural test, never silently mis-reads.
 * - The five rows are graphics-material.md §3.4's: `base_color` (rgb linear albedo, a = the material's own alpha),
 *   `emissive` (rgb linear emission, a = strength), `params` (x metallic, y roughness, z occlusion, w alpha cutoff),
 *   `params2` (x normal scale, y occlusion strength, z/w reserved) and `flags`.
 *
 * @note
 * - Transparency's MAGNITUDE is not part of it: opacity is a per-drawable value (VineDrawBlock::params.x), because
 *   one material is shared by every drawable that uses it. `base_color.a` is the material's own alpha, whose meaning
 *   the alpha mode decides.
 * - `flags` is a `uvec4` rather than four floats because its content is a bit map, not numbers: bits 0-4 are the
 *   texture-set slots (base colour, metallic-roughness, normal, occlusion, emissive, in that order) and bits 8-9 are
 *   the alpha mode (0 opaque, 1 mask, 2 blend). Bits 5-7 and 10-31 are reserved and written as zero.
 * - The member DEFAULTS are the default material's values, and vn::graphics::Material's constructor states the same
 *   ones: content without a material must look like content with a default one, so "the default material" has one
 *   definition rather than two.
 */
struct alignas(16) VineMaterialBlock {
    std::array<float, 4>         base_color{ 0.8f, 0.8f, 0.8f, 1.0f }; // rgb = albedo, a = material alpha.
    std::array<float, 4>         emissive{ 0.0f, 0.0f, 0.0f, 1.0f };   // rgb = emission, a = strength.
    std::array<float, 4>         params{ 0.0f, 0.5f, 1.0f, 0.5f };     // x metallic, y roughness, z occlusion,
                                                                       // w alpha cutoff.
    std::array<float, 4>         params2{ 1.0f, 1.0f, 0.0f, 0.0f };    // x normal scale, y occlusion strength, z/w reserved.
    std::array<std::uint32_t, 4> flags{};                              // bit0-4 texture slots, bit8-9 alpha mode; rest reserved.

    /**
     * @brief Field-wise equality of two blocks.
     *
     * @details
     * - A backend refreshes a material by comparing the block it WOULD send with the one the GPU already has, so this
     *   comparison is a type-level fact and not a backend detail.
     * - Defaulted on purpose: a member added here then enters the comparison by itself, whereas a hand-written field
     *   list in the backend is a second copy of this layout that can silently fall behind it — and its failure mode is
     *   a material edit that never reaches the GPU, i.e. a slider that does nothing with nothing to see in a log.
     *
     * @param a Left block.
     * @param b Right block.
     * @return true when every member is equal.
     */
    friend constexpr bool operator==(const VineMaterialBlock& a, const VineMaterialBlock& b) noexcept = default;
};

static_assert(sizeof(VineMaterialBlock) == 80U, "the material block is five 16-byte std140 rows");
static_assert(alignof(VineMaterialBlock) == 16U, "every member is a vec4 row, so the block's alignment is 16");
static_assert(offsetof(VineMaterialBlock, base_color) == 0U, "std140: the first row starts the block");
static_assert(offsetof(VineMaterialBlock, emissive) == 16U, "std140: one vec4 row between the two");
static_assert(offsetof(VineMaterialBlock, params) == 32U, "std140: the factor row follows the emission row");
static_assert(offsetof(VineMaterialBlock, params2) == 48U, "std140: the map-scalar row follows the factor row");
static_assert(offsetof(VineMaterialBlock, flags) == 64U, "std140: the flag row closes the block");

// The light block is the one L1 shape filled from scene values; it, its capacity and its packers live in
// LightAbi.hpp, so this header stays a leaf (dependency direction: ShaderAbi.hpp <- LightAbi.hpp <- a backend).

/**
 * @brief Per-pass shadow data block the shading reads (L1 shape).
 *
 * @details
 * - A shadow-casting light is sampled by mapping the shaded fragment into the LIGHT's clip space, so the shading
 *   needs the matrix that takes a VIEW-space position there — `light_vp * inverse(view)` — which is why this block
 *   carries a matrix and not just a bias: the shading already has the view position (a varying in the forward stage,
 *   a G-buffer attachment in the deferred one) and nothing else about the light camera.
 * - It is a PASS-level block, not a per-view one: the pipeline that builds a shadow pass owns the light camera that
 *   produced its map, and a program that samples no shadow declares no such binding at all (the deferred lighting
 *   program has a shadowed variant that declares it, and the forward program declares it unconditionally and switches
 *   at run time - see BuiltinShaders::shadowBindings).
 * - `params.x` is 1 while a map is bound (a shader must be able to take the unshadowed path with the same text) and 0
 *   otherwise; `y` is the light's CONSTANT depth bias (ShadowSettings::bias - the term adds a per-fragment slope term of
 *   its own, so `y` is the half a light owns); `z` is the light's shadow strength (ShadowSettings::strength: 1 hides the
 *   light where the map says occluded, 0 leaves the map without effect, without unbinding anything); `w` names which of
 *   the block's directional lights the map belongs to, so the map scales ONE light's term and never every light's (a
 *   light that casts none would otherwise lose its contribution wherever that one light is blocked — see the shadow
 *   term).
 * - The block says NOTHING about the map's size or filtering: the term averages a 3 x 3 grid and asks the sampler
 *   (`textureSize`) for the texel it steps by, so the nine comparisons share this block's one bias and one strength
 *   and no field had to be added for the grid (see `.ai/design/graphics-rendering.md` 2.7). The slope half of the bias
 *   is not a field either: it is the receiver's own depth gradient (`dFdx`/`dFdy` in the term), which is what a
 *   perspective map needs and what no per-light value could state for it.
 * - THE MATRIX IS IN THE SDK'S CLIP CONVENTION, THE MAP IS NOT: `view_to_light` maps a view-space position to the
 *   SDK's OWN clip space — x right, y up, z in [-1, 1] with -1 at the light's near plane and +1 at its far one (see
 *   Camera; `directionalShadowMatrix` and `spotShadowMatrix` both build `projection * view` in that convention and
 *   state it on the map through RenderTarget::setProducerViewProjection) — so the matrix means the same thing on
 *   every backend. Which CAMERA produced it (orthographic for a directional light, perspective for a spot) is not
 *   in this block: a matrix is a matrix, and the shading only maps through it.
 * - The MAP it is compared against is a GPU image the backend rasterised, and its two axes follow the backend's
 *   clip fold: reverse-Z (near = 1, far = 0) into a top-down image (v = 0 is world up, the same convention that
 *   makes the G-buffer upright). Both backends fold that way, so the convention is a requirement rather than a
 *   reading of one implementation.
 * - A shader therefore converts x/y by `xy * vec2(0.5, -0.5) + 0.5` and z by `1 - (z * 0.5 + 0.5)` before comparing —
 *   the z line IS the [-1, 1] -> [1, 0] remap, so a producer that stated a [0, 1] matrix here would sample the wrong
 *   end of the map — and getting either sign wrong is invisible: the picture loses its sun, or samples a mirrored
 *   texel. Each sign has been got wrong once; only a pixel read can tell, and
 *   `BackendParityTest.TheSameShadowMapIsTheSamePictureOnBothBackends` is the witness.
 */
struct alignas(16) VineShadowBlock {
    std::array<float, 16> view_to_light{}; // View space -> the SDK's light clip, column-major (see the conventions
                                           // above before sampling a map with it).
    std::array<float, 4>  params{};        // x = enabled, y = bias, z = strength, w = the light the map belongs to.
};

// The structs ARE the shader ABI: a member added here without updating the GLSL
// (the parameter blocks are declared once, in shaders/vine_params.glsl) must fail the build, not silently mis-read at
// run time.
static_assert(sizeof(VinePushRange) == 128u, "the push range is two mat4 - the device's guaranteed minimum");
static_assert(alignof(VinePushRange) == 16u, "the push range must stay std140 / root-constant aligned");
static_assert(offsetof(VinePushRange, model_view) == 64u, "std140: the second matrix follows the first");
static_assert(sizeof(VineBatchView) == 128u, "the batch view push is two mat4, the same 128-byte device floor");
static_assert(alignof(VineBatchView) == 16u, "the batch view must stay root-constant aligned");
static_assert(offsetof(VineBatchView, view) == 64u, "the view matrix follows clip_from_world");
static_assert(sizeof(VineDrawBlock) == 128u, "VineDrawBlock must be 1 mat4 + 1 vec4 + 1 std140 mat3");
static_assert(alignof(VineDrawBlock) == 16u, "VineDrawBlock must stay std140 / D3D-cbuffer aligned");
static_assert(offsetof(VineDrawBlock, params) == 64u, "VineDrawBlock std140 offset");
static_assert(offsetof(VineDrawBlock, normal) == 80u, "VineDrawBlock std140 offset");
static_assert(sizeof(VineShadowBlock) == 80u, "VineShadowBlock must be 1 mat4 + 1 vec4");
static_assert(alignof(VineShadowBlock) == 16u, "VineShadowBlock must stay std140 / D3D-cbuffer aligned");
static_assert(offsetof(VineShadowBlock, params) == 64u, "VineShadowBlock std140 offset");

VN_GRAPHICS_NS_END
