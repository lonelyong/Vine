# Review 41 — the frame's own rules carry four correctness defects, and six edges do not say what they do

Dated: 2026-12-02. Non-authoritative: this page records the review and the batch plan (`R41-1`..`R41-4`);
the normative text is the design page or header each finding cites.

Scope: `src/viz/graphics` (SDK headers and implementation), `src/plugins/gfx_backend_vk`, and the
`.ai/design/graphics-*` / `vk-backend.md` corpus. The review asked four questions: does the frame model
hold as a system, do the three-dimensional conventions match the specification and the industry, do the
API sentences match the code, and is every rule the framework owns enforced somewhere a gate can see.
Every finding was re-verified on 2026-12-02 against `69fc51c7` (after the `S8`/`S9` round); findings that
round closed are not repeated, and one claim the chat pass carried is withdrawn (see 4.3).

## 1. Method

1. Read the normative pages (`graphics-architecture.md`, `graphics-rendering.md`, `graphics-scene.md`,
   `vk-backend.md`), the open backlog, and the public surface (101 headers).
2. Walked the frame path end to end: declaration (`PassDesc`) → compile (`EngineCompile`, `SessionShape`,
   `FrameResources`) → plan validation (`Plan`) → backend materialisation (`Device`, `TargetObjects`,
   `DynamicRendering`) → answer (`FramePump`, `presentRecord`, `frameResult`).
3. Asked each rule three questions: where is it enforced, what does the enforcement read, and would a
   test notice if it stopped.
4. Asked the picture half against the industry: glTF 2.0, KHR_lights_punctual, Vulkan dynamic rendering,
   and the shading conventions the peer engines state.

## 2. Findings

### 2.1 What the review verified as sound

The findings in 2.2 are the exceptions; these are the checks that held, recorded so a later review
re-opens them on purpose rather than by accident:

- **Dependency direction**: the SDK's headers name no Vulkan type; the shipped backend implements the
  seam, and the `vnRenderBackendAbi()` handshake plus `VN_RENDER_BACKEND_ABI_VERSION` is the only channel
  across it (`G2`).
- **Frame model**: a pass is a declaration; the compile derives the order, the transient targets and the
  frame table; `PassScheduler` is the one order (dependencies first, announced order as the tie-break);
  the backend materialises and never reorders (`G3`).
- **3D conventions**: right-handed, Z-up (`kWorldUp = (0, 0, 1)` in the manipulator), CPU clip z in
  [-1, 1] (`Camera.hpp`), reverse-Z at the backend; `CompareOp::Less` mapping to the backend's greater
  comparison is the abstraction working, not a leak.
- **Material and shading**: the glTF 2.0 base set; GGX (Trowbridge-Reitz) + height-correlated Smith +
  Schlick over a Lambert lobe (`vine_brdf.glsl`); the normal map rebuilt from screen derivatives
  (`vine_material.glsl`, the cotangent frame), so no tangent channel is required; linear light with one
  sRGB store at the window; `std140` block sizes are `static_assert`ed (`LightAbi.hpp`).
- **Gates**: the `F/C/R/N/P/D/T` numbering and the check scripts catch what prose alone does not; this
  landing ran all five documentation gates green.
- **Tests**: the suite covers MSAA, shadows, the window path, multi-session and the barrier plan; the
  single-pass MSAA fixture is the one gap this review found (V1), not the rule.
- **Backlog credibility**: S6 and S11 describe the shadow limits as they are; S7 carried the one false
  sentence (the overflow report), and this landing corrects it.

The chat pass proposed five new cases. Four are the red-first tests of V1, V2, V3 and V8; the fifth
(multi-primitive transparent order) would pin the `N10` boundary, not fix a defect, and is not scheduled.

### 2.2 Findings

| # | Finding | Severity | Batch | Record |
|---|---|---|---|---|
| V1 | A multisampled target's sample buffers are stored `DontCare` by every pass that resolves, and the next pass into the same target `Load`s them | P0 | `R41-1` | `../bugs/graphics-msaa-picture-store-between-passes.md` |
| V2 | One transient identity declared with two shapes replaces and releases the first pass' target during the compile | P0 | `R41-1` | `../bugs/graphics-transient-one-name-two-shapes.md` |
| V3 | A transient without an extent is built in LOGICAL pixels, while `Target::extent` is DEVICE pixels | P0 | `R41-1` | `../bugs/graphics-transient-extent-in-logical-pixels.md` |
| V4 | `PassChain::restate` writes the row before `apply()`; a refused commit leaves the chain stating a shape the engine does not hold | P0 | `R41-1` | `../bugs/graphics-passchain-restate-before-apply.md` |
| V5 | The light overflow is never reported, although `LightAbi.hpp` and `graphics-scene.md` promise one `ChannelIgnored` per episode | P1 | `R41-2` | `../bugs/graphics-light-overflow-unreported.md` |
| V6 | The deferred path's background colour has two owners: `vec3(0.06)` in the shader and `#333333.toLinear()` in `RenderPass` | P1 | `R41-2` | `../bugs/graphics-deferred-background-two-owners.md` |
| V7 | The shadow camera clamps a spot cone to 85° while `Light` accepts 90°, so 85-90° spots light but never cast | P1 | `R41-2` | `../bugs/graphics-shadow-cone-clamped-to-85.md` |
| V8 | A viewport-less collection with auto-scaled content is cached as viewport-insensitive, and a later view with a viewport reuses it | P1 | `R41-2` | `../bugs/graphics-collection-memo-viewport-undeclared.md` |
| V9 | SDK comments name setters and an accessor the property spelling replaced, and one states the old ascending-order scheduler | P2 | `R41-3` | `../bugs/graphics-sdk-comments-name-removed-setters.md` |
| V10 | The 2026-12-02 comment conversion duplicated the `@brief` tag in 43 source files (repo-wide, not graphics-specific) | P2 | `R41-3` | `../bugs/base-brief-tag-duplicated-by-conversion.md` |

Three claims from the chat pass are **not** findings and must not enter a batch: the per-row transparent
sort box (4.1), the input events' mixed units (4.2) and `removePass`'s release of an explicit target
(4.5). One claim is withdrawn (4.3); two more are traps worth stating (4.4, 4.6).

## 3. The four correctness defects (R41-1)

All four are defects of a rule the frame owns, not of one backend's implementation. Each record in
`../bugs/` states symptom, root cause, fix shape and a red-first test.

### 3.1 V1 — the resolve's store is decided per pass, the load per target

`DynamicRendering::beginRendering` derives the store from "this pass resolves" (`colour_resolved =
!attachments.picture.empty()`), which is true for **every** pass into a multisampled target
(`TargetObjects::beginPass` makes `picture` the resolve target whenever `isMultisampled()`). So every
pass stores the sample buffers `DontCare`. `Device.cpp` derives the load from `preserve =
target.holdsPicture()`, which is true for a later pass, so the later pass `Load`s what the earlier pass
said nobody would read. `BuiltinPipeline::buildForwardPath` builds main / background / forward_transparent
against one multisampled `picture`, so the shipped recipe is the witness. The missing fact is a frame
fact the backend cannot see: "is this pass the last writer of this target this frame". On an immediate-mode
driver the bytes often survive, which is why the single-pass `MsaaTest` fixture stays green.

### 3.2 V2 — one transient identity, two shapes

`FrameResources::resolveTransient` keys the table by identity alone and replaces the target on a shape or
size change, calling `releaseRenderTarget` on the old one. `SessionShape::resolveTransientTarget` has
already handed that old target to the earlier slot and its pass. `Target`'s own note says a transient is
"shared with every pass declaring the same identity and shape"; nothing refuses a second shape, and
`validatePlan` checks `Target::isValid` per pass only. The second declaration therefore tells the device
to forget a target the first pass still draws into, every frame.

### 3.3 V3 — the frame's area is logical, the extent is device

`Target::extent` says DEVICE pixels; `EngineFrame::width`/`height` say LOGICAL pixels; `resolveTransientTarget`
uses the latter for "the frame's area". At ratio 2 the transient is half the surface's device size, and
nothing reports it. The compile already computes `device_width`/`device_height` from `frame_->pixel_ratio`
for its picture-shape check, so the right number exists twice in one function's neighbourhood.

### 3.4 V4 — restate mutates before it commits

`PassChain::restate` does `row->declaration = desc; return apply();`. When `PassRegistry::apply` refuses
(the frame's gate answers Busy, or the plan is invalid), the row keeps the new declaration; the caller
gets `false`, and a later unrelated `apply()` commits the change it was told did not happen.
`setPassEnabled` / `setShadingMode` both reach this path.

## 4. What is not a defect

### 4.1 Per-row transparent sort box

`DrawListBake` computes one `sort_box` per row and passes it to every primitive of that row. That is the
**object-level approximation** `graphics-scene.md` `N10` states: one row is one node, a node's primitives
are its submeshes, and stronger order is `Node::setDrawOrder` or a split. The chat pass called it a
defect; it is the stated boundary, and no trigger is recorded for changing it. A multi-primitive
transparent case would pin the boundary as it is, not fix a defect; none is scheduled.

### 4.2 Input events carry three units

`MouseEvent` is device pixels, `ScrollEvent.x`/`y` are logical, `ResizeEvent` and `SceneView::resize` are
the surface's own (device and logical respectively). Each field documents its unit, and the host's
conversion is stated in `SceneView::resize`'s note. This is a trap, not a defect: the mixed family is
deliberate (a wheel is routed in the host's layout space), and changing it is an API break with no
consumer asking for it.

### 4.3 Withdrawn: `packLightBlock`'s returned count

The chat pass read `return packed + (has_ambient ? 1U : 0U);` as one over. It is one over **only** if the
ambient is the synthesized fill; the contract says "the fill is NOT part of the returned count", and an
announced ambient light **is** a light the block represents. The code matches the header. What is missing
is the consumer of the return (V5), not the number.

### 4.4 `FrameThreadingOutcome::status` defaults to `Applied`

`FrameCallOutcome` defaults `NotReady`; `FrameThreadingOutcome` defaults `Applied`, so a default-constructed
value claims a call was applied. It is a G4 nit with no misread in the tree (every producer sets it); the
API-defaults sweep, if one happens, should decide one rule for "what happened" values.

### 4.5 `removePass` releases the pass' explicit target

`SessionShape::removePass` calls `releaseRenderTarget(pass->renderTarget())` unless that target is the
transient the slot owned. `RenderDevice::releasePass`'s note states this ("`RenderEngine::removePass`
releases the explicit one in the same place"), and `releaseRenderTarget`'s premise - no frame in flight
still names it - holds because removal is a between-frames edit. What is left is a COST: a second pass
that still names the target loses the device's copy and gets it rebuilt on the next frame, and a host
that holds the target loses its device state without asking. A refcount or a "last namer" check would
remove the rebuild; no consumer has measured it, so it stays a stated cost. Trigger: a per-frame rebuild
measured after removing a pass that shared a target.

### 4.6 `presentRecord()` and `frameResult()` are two reads

`FramePump::publishAnswer` stores `present_` first and then `result_` under the lock, so a host that calls
`presentRecord()` and `frameResult()` can straddle a publication. It is a trap, not a defect: `FrameResult`
carries its own `frame` and `present`, so the correlated read is `frameResult()` alone, and
`presentRecord()` is documented as the picture-only half. A host correlates on `frame`; no batch.

## 5. Industry gaps recorded, not scheduled

These are not defects: each is a decision the design states, and each now has a trigger in the backlog.

- **No image-based lighting.** Forward and deferred ambient multiply by `(1 - metallic)`, and the
  background cube is never reused as a reflection. A metallic surface with no direct light is black,
  while glTF's `metallic` is a legal input. `T86`.
- **The diffuse lobe carries no `1/π`** (`vine_brdf.glsl` says so on purpose, to avoid re-exposing the
  existing scenes), while the GGX specular carries its `1/π`. The diffuse:specular ratio therefore differs
  from a glTF reference by π. It is a stated engine unit, not a bug; a glTF parity claim would have to
  convert.
- **Light intensity is unitless and attenuation is `1/(d²+1)`**, where KHR_lights_punctual states
  candela/lux and `1/d²`. The range window and the spot edge are already right. `T87`.
- **Shadows**: one 2D map, the first casting light, a 3×3 hard comparison, and a directional fit to the
  whole content box. `S6` (point/cube) and the cascade/soft work stay trigger-gated.
- **The deferred G-buffer stores the full view position** (RGBA16F) instead of rebuilding it from depth:
  4 x RGBA16F + D24 is about 36 B/px, where a D32F depth and a reconstruction would save 8 B/px and give
  a more precise slope for the shadow bias. The current choice is acceptable; what is missing is a
  bandwidth measurement, and a change would have to name one.
- **No tone mapping or exposure**: an ADR decision; the consequence is that the first clipping point is
  the swapchain store, where HDR emissive clamps.
- **World precision**: vertex positions and the draw block's model are `float`; the backend folds
  `view * model` in double, which protects the matrix but not the vertex. At 1e6 the quantisation is
  about 0.1 m. The supported range is not stated anywhere a host reads.
- **The window's depth is D24**, so reverse-Z precision is capped by a 24-bit UNORM even where D32F is
  available on the 1.3 floor; a window depth readback is therefore unsupported. A host that needs the
  precision gets no choice, and no capability reports the limit.
- **`RenderTarget::ColorFormat::RGBA8` does not carry its transfer function**: an off-screen RGBA8 is
  `*_UNORM` (linear data) and a window RGBA8 is sRGB, so one enum value means two things by role. The
  design states it; a host that draws a lit result into an off-screen RGBA8 still meets the banding the
  note warns about. If a second consumer appears, split the value or let the target state its transfer.
- **Capability gaps with no item**: no stencil (outline highlight, section cap) and no user clip plane
  (CAD sectioning) - `T88`; no GPU picking, occlusion culling, compute or indirect draw; a single UV
  set, no skinning/morph and no primitive restart. LOD and selection have items (`T1`, `T2`); the rest
  have no trigger, so they stay recorded here and do not enter the backlog.
- **The public surface has no consumer census**: 101 headers, and a member may be public with only a
  test calling it. The chat pass proposed a public-member x caller census to mark unconsumed members as
  trigger-gated, the way `T30` did. No census is scheduled; the trigger is a batch that adds a public
  member whose only caller is a test. The chat pass' last fragment, `MemoryUsage`, is not an example of
  an unconsumed member: it is `Features::Feature::MemoryUsage`, answered by the shipped backend and
  asserted in `tests/test_vk/MemoryTest.cpp`, and the guide's memory paragraph points a host at it.

## 6. Batch plan

| Batch | Contents | Why this order | Done when |
|---|---|---|---|
| `R41-1` | V1, V2, V3, V4 | V3 and V4 are local; V2 is one plan refusal; V1 needs the compile's "last writer" fact and is the only one that touches the backend's store rule | four red-first tests (one per record) and the device pixel case for V1 |
| `R41-2` | V5, V6, V7, V8 | each is one owner or one report, and none depends on `R41-1` | the four records' tests, plus `test_vk` green |
| `R41-3` | V9, V10 | documentation and a gate; V10 is repo-wide and should run alone | the sentences corrected, the gate reddens on a `Class::member` that does not exist and on a second `@brief` in one block |
| `R41-4` | the orbit zoom floor (`T85`), IBL (`T86`), light units (`T87`), stencil/clipping (`T88`) | trigger-gated; no code before the trigger | the backlog rows `T85`-`T88` fire |

`R41-1`'s order inside the batch: V3 (one number), V4 (one commit), V2 (one refusal), V1 (the frame fact).

## 7. References

- Code: `src/viz/graphics/src/{EngineCompile,SessionShape,FrameResources,PassChain,BuiltinPipeline}.cpp`,
  `src/plugins/gfx_backend_vk/src/internal/{Device,TargetObjects,DynamicRendering}.cpp`,
  `src/viz/graphics/sdk/vine/graphics/{Target,RenderPass,RenderDevice,LightAbi}.hpp`.
- Records: `../bugs/` (the ten records in §2), `../backlog/graphics.md` (T82-T88).
- Decisions: `../decisions/ADR-2026-10-22-msaa-target-property.md`,
  `../decisions/ADR-2026-11-15-vk-keeps-one-frame-in-flight.md`.
