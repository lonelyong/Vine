# ADR-2026-12-21: the normal matrix of a draw placement is packed per draw

- Status: accepted (specified 2026-12-21; implemented 2026-12-21, backlog `T118`)
- Date: 2026-12-21
- Related: `../design/graphics-material.md` (§2.12, §3.8 F12, C7, R5, N7, T8), `../design/graphics-shader-params.md` (§2.2, §2.9, §4.3, §9.3), `shaders/vine_normal.glsl`, `builtin_forward.vert` / `builtin_gbuffer.vert`, `ShaderAbi.hpp` (`VineDrawBlock`), `DrawAbi.hpp` (`packDrawBlock`)
- Supersedes: `ADR-2026-11-28-the-normal-transform-is-the-inverse-transpose.md` (deleted; git keeps it)

## Background

Both built-in content vertex stages turn the authored normal by `transpose(inverse(mat3(vn_model_view)))` inside
`vine_normal.glsl`'s `vnTransformNormal`. The ADR of 2026-11-28 landed that spelling for correctness (a non-uniform
placement is legal) and put the whole transform on the vertex stage because a normal matrix computed on the CPU cannot
serve an INSTANCED draw, whose instance matrix is per-instance vertex data and never reaches the per-draw packing.

The inverse transpose is a CONSTANT PER DRAW for every non-instanced draw: the vertex stage repeats one 3x3 inverse once
per vertex of the model. Measured on `F:\parts\dvsxcv.stl` (ASCII STL, 2,105,036 triangles = 6,315,108 per-corner
vertices, drawn unculled at the time): the inverse is roughly 35-40 ALU operations per vertex - about 2e8 ALU operations
per frame on that model, and the depth program reuses `builtin_forward.vert`, so the same vertex stage runs there unless
the driver eliminates the dead varying. It is NOT the frame's main cost (unlit / wireframe reached about 90 fps with the
same vertex stage; the lit fragment stage is what took the frame to about 50 fps), so this is a proportionality and
hygiene change, not the lever that fixes the frame rate.

Industry practice is the per-draw uniform: three.js keeps `normalMatrix` (mat3, `transpose(inverse(mat3(modelView)))`) per
mesh and derives the instanced factor from `instanceMatrix` in the vertex stage; Unity keeps `unity_WorldToObject` per
object and both the forward and inverse matrices per instance in its instancing buffer; Unreal keeps a per-primitive
inverse-transpose uniform.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Per-draw normal matrix in `VineDrawBlock` (CPU computes `transpose(inverse(mat3(view * model)))` once per command); the instance factor stays in `vine_normal.glsl` under `VN_INSTANCED` (this ADR) | The non-instanced path (every shipped content draw) turns the normal with one `mat3 * vec3`; the packer stays the one writer of the block; no new binding, no push-range change | `VineDrawBlock` grows 80 -> 128 B (a draw-block ABI change: `VineDrawBlock` is in the backend contract closure) and the inverse rule has a C++ implementation beside the instanced GLSL one |
| B. Per-instance normal matrix as a second vertex attribute (Unity's instancing buffer) | The inverse-transpose rule has one home (C++) | The instance stream is a public `BufferSlice<float>` of 16-scalar matrices; the next free attribute locations are 16+ (Vulkan guarantees only 16 vertex attributes and locations 0-15 are already in the ABI), and nothing in the tree draws instanced content hot |
| C. Keep the per-vertex inverse (status quo, 2026-11-28) | One implementation of the rule; no ABI change | One 3x3 inverse per vertex per frame in both content stages and in the depth program |
| D. Put the normal matrix in the push range | No block growth | `VinePushRange` is 128 B = Vulkan's guaranteed minimum and is the whole host-program contract (ADR-2026-11-26); no room |
| E. Move `projection` out of the push range into a view block to free space | - | Re-opens the view block deleted by review 17 `W5` (`G8`, `G12`) and changes the host-program contract |
| F. Transform the normal in the fragment stage with the per-draw matrix | No vertex-stage inverse | Fragments outnumber vertices; a per-fragment mat3 multiply is more work than one per-vertex |
| G. Variant bit or a second program for uniform-scale placements | Keeps the cheap spelling where it is valid | The placement property can change per frame, so a variant per placement shape multiplies programs; rejected 2026-11-28 (`G8`, `G10`) |

## Decision

1. **`VineDrawBlock` gains `normal`** - `mat3` in std140 (three `vec4` columns, 48 B), appended after `params`: `model` at
   0 (64 B), `params` at 64 (16 B), `normal` at 80 (48 B), block size 128 B. The existing offsets do not move. `normal`
   is `transpose(inverse(mat3(model_view)))` of the draw's `view * model`: the inverse transpose of the DRAW placement,
   in VIEW space (the lights are view space).
2. **`packDrawBlock(model, model_view, opacity, point_size, out)`** computes `normal` from `model_view` - the same
   `camera.view * model` the backend already builds for the push range in `ContentDraw.cpp`'s `pushConstantsOf` - so the
   one packing rule writes every field (`DrawAbi.hpp`'s contract; `C8` of `graphics-shader-params.md`).
   `Matrix3x3::inverted()` returns the original matrix when the determinant is zero: the packed value is then
   deterministic (the raw upper 3x3) and the collapsed placement's picture stays undefined as `N7` states.
3. **`vine_normal.glsl` keeps the one rule statement** (`vnTransformNormal`), now a plain `mat3 * vec3` over the packed
   matrix; an INSTANCED draw composes the per-instance factor in the vertex stage from `vn_InstanceModel`
   (`transpose(inverse(mat3(vn_InstanceModel)))`), appending the instance factor first and the draw factor second -
   `(view * model * instance)^-T = (view * model)^-T * instance^-T`. Both content vertex stages call the same rule; the
   depth program reuses `builtin_forward.vert` unchanged.
4. **Both content vertex stages already declare `VN_PARAM_DRAW`** (for `params.y`), so no binding, descriptor or
   push-range change accompanies the block growth; `VineDrawBlock::model` stays the object -> world matrix for host
   stages (`Y8`).

## Consequences

- Good: non-instanced draws (all shipped content) replace a per-vertex 3x3 inverse with one `mat3 * vec3`; the CPU pays
  one 3x3 inverse per recorded command; the block is the natural home (`G14`: the value is a per-drawable fact); matches
  three.js / Unity / Unreal.
- Bad / cost: `VineDrawBlock` is in the backend contract closure (`ShaderAbi.hpp`), so `VN_RENDER_BACKEND_ABI_VERSION`
  moves and the `scripts/backend_abi_baseline.txt` line is appended; `packDrawBlock`'s signature changes (the SDK public
  surface, `DrawAbi.hpp`); `DrawBlockTest`, `ShaderAbiTest` (`DrawBlockIsOneMatrixPlusTheParameterSlot`, size and
  offsets), `EmbeddedShadersTest` (the vertex-stage spelling) and the vk backend call site change together. `G1` is paid:
  the inverse-transpose formula now has a C++ implementation (draw factor) and a GLSL implementation (instance factor
  only) - each computes the factor of the matrix it owns (`G14`), and the pixel witness of
  `VkContentDrawTest.ANonUniformlyScaledDrawTransformsItsNormalByTheInverseTranspose` stays the proof that the two agree
  for the placed path.
- Trigger (when to reopen): a hot INSTANCED draw appears (the per-instance inverse then shows up) - the per-instance
  normal matrix attribute of option B is the next step (backlog `S33`).

## Evidence

- `src/viz/graphics/shaders/vine_normal.glsl` (`vnTransformNormal`), `builtin_forward.vert`, `builtin_gbuffer.vert`
- `src/viz/graphics/src/BuiltinShaders.cpp` (`depthOnlyProgram` reuses `kBuiltinForwardVert`)
- `src/viz/graphics/sdk/vine/graphics/ShaderAbi.hpp` (`VineDrawBlock` 80 B, static_asserts), `DrawAbi.hpp` / `DrawAbi.cpp`
  (`packDrawBlock`), `shaders/vine_params.glsl` (`VineDrawBlock` block)
- `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp` (`pushConstantsOf`, `packDrawBlock` call site),
  `FrameScratch.cpp` (sizes from `sizeof(VineDrawBlock)`)
- `ADR-2026-11-28-the-normal-transform-is-the-inverse-transpose.md` - the correctness rationale this ADR keeps; deleted
  because this ADR replaces it (git keeps it)
- `../design/graphics-material.md` §2.12 / §3.8 F12; `../design/graphics-shader-params.md` §2.2 / §2.9 / §4.3
- `tests/test_graphics/DrawBlockTest.cpp`, `ShaderAbiTest.cpp`, `EmbeddedShadersTest.cpp`,
  `tests/test_vk/ContentDrawTest.cpp` (`ANonUniformlyScaledDrawTransformsItsNormalByTheInverseTranspose`)
- measurement: per-vertex inverse ~35-40 ALU operations x 6,315,108 vertices on the STL above; unlit / wireframe ~90 fps
  vs lit ~50 fps with the same vertex stage (the vertex stage was not the frame's limiter; MeshStudio interactive
  observation, 2026-12-21)

## Amendment (2026-12-21, implementation)

- **The C++ inverse transpose exposed a defect in `base/math`**: `Matrix3x3::invert()` stored the cofactor matrix
  instead of its adjugate (the transpose of the cofactor matrix), so it answered the inverse TRANSPOSE - the inverse
  only for a symmetric matrix, which a diagonal-only test could not tell apart. `packDrawBlock` is the first
  non-symmetric caller. The defect is fixed in `Matrix3x3.cpp` (`inverse(r, c) = cofactor(c, r) / det`) and pinned by
  `Matrix3x3Test.invertIsTheTrueInverseNotItsTranspose`; `packDrawBlock` writes `placement.inverted().transposed()`,
  and the pixel witness (`VkContentDrawTest.ANonUniformlyScaledDrawTransformsItsNormalByTheInverseTranspose`, singular
  placement case included) reads the inverse-transpose direction.
- **Names landed**: `vine_normal.glsl` carries `vnTransformNormal(mat3, vec3)` (the multiply) and, under
  `VN_INSTANCED`, `vnTransformInstanceNormal(mat3, vec3)` (the instance factor); `ContentDraw.cpp` builds
  `model_view = camera.view * command.model_matrix` once and hands it to `packDrawBlock` and `pushConstantsOf`.
- **ABI**: `VineDrawBlock` is 128 B (`model` at 0, `params` at 64, `normal` at 80); `VN_RENDER_BACKEND_ABI_VERSION`
  moved to 39u together with the `T119` `PassRenderState` layout in the same batch, and both are recorded in
  `scripts/backend_abi_baseline.txt`.
