# ADR-2026-12-31: Value equality is defaulted and host-boundary edits throw

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-geometry.md` §2.5 / F12 / N2 / N13, `../design/graphics-scene.md` 4.1,
  `../design/graphics-rendering.md` F20;
  `src/base/core/sdk/vine/Buffer.hpp`, `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`,
  `Primitive.hpp`, `ShaderProgram.hpp`, `Node.hpp`.

## Background

Three related maintenance traps sat at the boundary between values and their consumers:

1. `Geometry.cpp` carried hand-written `sameChannel()` and `samePrimitive()` field lists beside `AttributeChannel`,
   `GeometryChannel` and `Primitive`. Adding a field to one of those values silently changed nothing in the no-op test
   unless the author remembered the second list (`G1` / `G12`).
2. Host contract violations were encoded in unrelated return types: `ShaderProgram::setStage()` returned `bool` for an
   out-of-range index while `Geometry`'s per-primitive mutators had just become `void` + `std::out_of_range`;
   `AttributeChannel::components` allowed any `std::uint32_t`, so a value above 4 survived to the Vulkan backend and
   became an undefined vertex format there. `ShaderProgram` also bumped its revision for no-op clears/replacements.
3. `NodeCacheStats` / `Node::cacheStats()` was a struct with one field left over from the removed per-node bounds
   cache; its name promised a cache-stats bundle the node no longer has, beside `Geometry::localBoundsComputationCount()`
   which already returns its witness as a scalar.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep hand-written comparisons and bool returns | No client changes | Field drift is silent; a caller learns about an invalid contract through a return value it can ignore; the backend diagnoses a bad stride too late |
| B. Add `operator!=` and field-list helpers | Explicit under all C++ versions | Two places to extend per field; C++20 already rewrites `!=` from `==` |
| C. **Default `operator==` on the descriptor values, validate at the host boundary, and name the Node witness as a scalar** | One definition per value; contract violations throw where the value enters the module; the observation port says what it measures | Small public API edits: `ShaderProgram::setStage` returns `void` and throws; `NodeCacheStats` / `cacheStats()` are removed in favor of `layerUnionRecomputeCount()`; per-value `operator==` is public |

## Decision

Chose **C**.

1. `BufferSlice<Element>`, `AttributeChannel`, `GeometryChannel`, `Primitive` and `ShaderStage` get defaulted
   `operator==` over every field. `Geometry.cpp`'s `sameChannel()` / `samePrimitive()` helpers are deleted and the
   setters compare with `==`. Equality is value/handle equality, never buffer-byte equality; bytes belong to
   `Buffer::revision()`.
2. `AttributeChannel::kMaxComponents = 4` names the float-vertex stride ceiling (a vec4). `Geometry::addBuffer()`
   throws `std::invalid_argument` for a component count above it before the empty-channel removal check; the value is
   validated once where it enters `Geometry`, not in each backend.
3. `ShaderProgram::setStage()` returns `void` and throws `std::out_of_range` for an index at or past `stageCount()`.
   `addStage()` bumps once; `clearStages()`, `replaceStages()` and `setStage()` bump only when the stage list actually
   changes. `ShaderStage` is a value type compared field for field.
4. `NodeCacheStats` and `Node::cacheStats()` are removed. `Node::layerUnionRecomputeCount()` returns the scalar
   rebuild counter of `subtreeLayerUnion()`, the same observation-port shape `Geometry::localBoundsComputationCount()`
   uses. Positional-object reads are not a walk and move nothing.
5. `Primitive::setInstanceCount()` deliberately keeps the authored limit as stated and clamps only at
   `instanceCount()` read time: growing a stream later is still bounded by the stated limit. Changing that limit is a
   primitive value change even when the current capacity hides the difference; the field/method comments say so
   instead of adding a normalization step.

## Consequences

- A field added to a stream descriptor or a primitive takes part in no-op detection automatically.
- Out-of-range stage indices and oversized attribute strides now fail at the SDK boundary with exceptions; no
  boolean/undefined-format side channel remains.
- `NodeCacheStats` disappears from the public surface; the ABI contract closure hash changes because `Node` is read
  through `DrawItem`, so `VN_RENDER_BACKEND_ABI_VERSION` moves to 45u with a new baseline line. No `Node` layout size
  changes (the counter is still one `uint32_t`).
- `Geometry::addBuffer()` and `ShaderProgram` stage edits reject contract violations before touching state.

## Evidence

- `GeometryTest.OpenAttributeChannelList` (oversized components rejected), `GeometryTest.NormalsChannelAndRevision`,
  `GeometryTest.PrimitiveAndInstanceEditsAnnounceTheShapeChange` (defaulted equality drives the no-op tests).
- `ShaderProgramTest.StageEditsAnnounceOnlyRealChanges`.
- `SceneTest.TheLayerUnionCounterReadingItDisturbsNothing`,
  `SceneTest.TheSubtreeLayerCacheInvalidatesOnDeclarationsAndStructure`.
- `scripts/check_backend_abi.py` at 45u; `test_graphics`, `test_geom_spatial`, `test_vk`.

## Amendment 2026-12-31: the layer witness is deleted with its cache

`Node::subtreeLayerUnion()` and `Node::layerUnionRecomputeCount()` were removed when `Scene::boundingBox()` moved to
live rows and the node layer cache had no remaining consumer; see
`ADR-2026-12-31-scene-box-reads-live-rows.md`. `NodeCacheStats` / `cacheStats()` remain removed.
