#pragma once
#include "graphics_global.hpp"

#include <vine/math/Matrix4x4.hpp>

#include "ShaderAbi.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief Packs the per-drawable block a content program reads.
 *
 * @details
 * - THE ONE PACKING RULE for `VineDrawBlock`, and a rule rather than a `memcpy` because four of its facts fail
 *   silently:
 *   - the matrix is COLUMN-MAJOR (the math module's convention): element (row, column) lands at `column * 4 + row`.
 *     A transposed packing is invisible with an identity, a scale or any other symmetric matrix - most test content -
 *     and shows up later as "the model rotates the wrong way", which reads as a modelling bug;
 *   - TRANSLATION therefore lives at indices 12..14, the same fact seen from the bytes;
 *   - `params.x` is the effective opacity and `params.y` the point size in framebuffer pixels; `z`/`w` are the user
 *     slot and pack as zero, never as a leftover;
 *   - `normal` is `transpose(inverse(mat3(model_view)))` - the inverse transpose of the DRAW placement, in view
 *     space, because that is where the lights are (see `VineLightsBlock`). It is emulated as three std140 columns:
 *     column `c`, row `r` at `c * 4 + r`, and lane 3 of every column is padding packed as zero.
 * - THE DEGENERATE PLACEMENT: `Matrix3x3::inverted()` answers the ORIGINAL matrix when the determinant is zero, so a
 *   collapsed placement (a zero scale on an axis) packs the raw upper 3x3 and stays deterministic; the draw's
 *   picture there is undefined (`graphics-material.md` N7).
 * - THE INSTANCE FACTOR IS NOT HERE: an instance matrix is per-instance vertex data and never reaches the per-draw
 *   packing, so an INSTANCED draw composes `transpose(inverse(mat3(vn_InstanceModel)))` in the vertex stage before
 *   this matrix (`(view * model * instance)^-T = (view * model)^-T * instance^-T`, see `vine_normal.glsl`).
 * - Every field is written: a block left as whatever the previous owner of these bytes wrote is a shader reading
 *   another drawable's values.
 * - This header, not `ShaderAbi.hpp`: the block's SHAPE is the ABI (there), but filling it needs the math module, and
 *   the shape header stays dependency-free (see that header's note; the same split as `LightAbi.hpp`).
 *
 * @param model      Object -> world matrix, column-major expected (see above).
 * @param model_view `view * model` for THIS drawable - the same product the backend hands the push range, so the
 *                   placement is built once per recorded command and both consumers read one value.
 * @param opacity    The drawable's EFFECTIVE opacity (`DrawItem::opacity` after resolution).
 * @param point_size Point size in framebuffer pixels (`ResolvedRenderState::pointSize`; 1.0 means nobody authored one).
 * @param out        Receives the block; every field is written.
 */
VN_GRAPHICS_API void packDrawBlock(const vn::math::Mat4d& model,
                                   const vn::math::Mat4d& model_view,
                                   float                  opacity,
                                   float                  point_size,
                                   VineDrawBlock&         out) noexcept;

/**
 * @brief Packs the 128-byte batch view push range for one packet.
 *
 * @details
 * - `clip_from_world` is `folded_projection * view` (column-major), the packet view fact every batch stage multiplies
 *   a record's world position by; `view` travels beside it for view-space shading and host batch stages.
 * - Every field is written on every call.
 *
 * @param folded_projection The pass' projection already folded into the device clip convention.
 * @param view              The packet's world-to-view matrix.
 * @param out               Receives the packed view push range.
 */
VN_GRAPHICS_API void packBatchView(const vn::math::Mat4d& folded_projection,
                                   const vn::math::Mat4d& view,
                                   VineBatchView&         out) noexcept;

VN_GRAPHICS_NS_END
