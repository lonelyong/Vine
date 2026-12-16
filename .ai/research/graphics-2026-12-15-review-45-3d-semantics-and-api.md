# Review 45 — 3D semantics and the asset boundary: what the engine knows, and what an asset can still say

Dated: 2026-12-15. Non-authoritative: this page records the review and the fix shapes; the
normative text is the design page or header each finding cites.

Status (2026-12-15): F1 and F3–F9 are fixed; F2 (`T109`, the asset-import bridge) stays open by agreement.

Scope: `src/viz/graphics` (SDK headers and implementation), `src/plugins/gfx_backend_vk`, the asset
boundary (`src/base/models`, `src/loaders/meshio`, `src/loaders/imageio`), the shipped shaders and
the `.ai/design/graphics-*.md` / `vk-backend.md` corpus. This pass asks the three-dimensional
question again at the current tree: which conventions are stated and owned, which are only assumed
in code, and where the module's concepts and public API disagree with a 3D practitioner's
expectations (glTF 2.0 core + `KHR_lights_punctual`, an OSG-style scene graph, Filament/three.js
material practice, CAD and robotics usage).

The previous three-dimensional pass was review 11 (2026-11-25, `graphics-2026-11-25-review-11.md`).
This page verifies what landed since then and records only findings that are not already owned by a
design point, a backlog row or a bug record.

## 1. Method

1. Read the normative pages (`graphics-material.md`, `graphics-scene.md`, `graphics-rendering.md`,
   `graphics-navigation.md`, `graphics-geometry.md`, `graphics-shader-params.md`,
   `graphics-content-lifecycle.md`, `graphics-frame-pipeline.md`) and the open backlog.
2. Walked the picture from an asset to a pixel: `models::Model` -> `meshio` -> `SceneBuild` ->
   `Material`/`Geometry` -> `Scene` publication -> `PassDesc`/`BuiltinPipeline` -> frame compile ->
   vk backend -> shader ABI.
3. Walked the query path in the other direction: `Picker` / `RayIntersection` ->
   `CameraSnapshot::screenRay` -> `worldMatrix` / instance matrices.
4. Checked the public API's 3D vocabulary against the engine's own support: glTF 2.0 material and
   light fields, texture slot semantics, mirrored placements, vertex colours, sampler/mip state and
   the light block ABI.

## 2. What held at this tree

| Area | What was verified | Where |
|---|---|---|
| World conventions | Right-handed, Z-up, world unit left to the host (CAD/robotics neutrality); camera default is a top view with +Y up | `graphics-navigation.md §2.9`, `Camera.hpp` |
| Clip convention | SDK projection is the classic GL [-1, 1] z; the backend folds to Y-down reverse-Z at one boundary; culling, `View::viewProjection()` and `CameraSnapshot::screenRay()` read the SDK projection, not the device fold | `Camera.hpp`, `ShaderAbi.hpp` (`VinePushRange`) |
| Camera domain | Impossible perspective/orthographic/aspect/lookAt states are refused and change nothing; screen ray has one implementation (`CameraSnapshot::of(...).screenRay`) | `Camera.cpp`, `graphics-navigation.md` C7 |
| Normals and mirroring | Normals use the inverse transpose of the combined model-view; mirrored nodes flip front-face/winding and `vnFacingNormal` turns the shading normal back to the authored side | `vine_normal.glsl`, `vine_material.glsl`, `DrawItem::reversesWinding`, `graphics-scene.md §2.13` |
| Shading | One metallic-roughness vocabulary (glTF 2.0 core) and one GGX/Smith/Schlick BRDF shared by forward and deferred; the base/MR/normal/occlusion/emissive slot mapping and its absent-slot constants live in one GLSL fragment | `graphics-material.md §2.1`, `§2.12`, `vine_material.glsl`, `vine_brdf.glsl` |
| Material values | Asset / `MaterialInstance` split, sparse override bits, revision on every edit, resolved values shared by both paths; sampler is a value separate from the texture | `Material.hpp`, `MaterialInstance.hpp`, `Sampler.hpp` |
| Scene graph | Strict single-parent tree, TRS + pivot, `AutoTransform` per-view placement as a value, layers and `drawOrder`, documented total-order draw sort; immutable scene publication; per-view memo | `graphics-scene.md §2.1`, `Node.hpp`, `AutoTransform.hpp`, `graphics-frame-pipeline.md` F1/F2 |
| Frame and backend | Passes are declarations; the engine compiles a frame; `ContentCaches` live on the device and are shared by its frame drivers; backend seam carries no Vulkan type; explicit outcome values, `std::optional` for absence, borrowed `raw_ptr` for non-owning handles | `RenderBackend.hpp`, `Device.hpp`, `RenderEngine.hpp` |

The following are **declared boundaries**, not defects; each has an owner and a trigger:

- The frame compiler is not a render graph: no resource aliasing, implicit barrier derivation or
  lifetime analysis (`graphics-frame-pipeline.md §2.12`).
- One engine drives one surface; several windows are several engines sharing one device
  (ADR-2026-11-13).
- A host shader receives the 128-byte push range (projection + model_view) and the draw block, not
  a general view/frame uniform block (ADR-2026-11-26).

## 3. Findings

This page's own numbering. Severity is `P1` (wrong or silently lossy for ordinary 3D content),
`P2` (wrong in a reachable 3D case or a contract that is promised but unenforced), `P3` (maintenance
or consistency).

### 3.1 F1 (P1) — The material texture-slot contract is documented, not enforced anywhere

**Evidence.**

- `graphics-material.md §2.9` says a slot's identity decides binding and colour space: base colour
  and emissive must be sRGB formats, metallic-roughness / normal / occlusion linear; only BaseColor
  may be a cube map; a slot with the wrong format is reported once per episode.
- `graphics-material.md §5.1` C2 says the slot's kind/format contract is checked by the material and
  an error does not fall back to a fallback image; its acceptance row names a `MaterialSlotCheckTest`
  that does not exist.
- `Material::setTexture` (`Material.cpp`) assigns any `Texture` after a pointer/sampler equality
  check only; the header note says the texture is "not validated here beyond its kind" and that a
  cube map outside the base slot gets a declared-kind fallback and a per-slot report.
- `ProgramVariant::variantOf` (`ProgramVariant.cpp`) chooses `VN_TEXCOORD_CUBE` from the geometry's
  texcoord width, not from the texture's `Kind`; the material's slot is not consulted.
- `ContentCaches::resolveTextures` (`ContentCaches.cpp`) uploads and binds any complete `Texture`
  from a slot (`viewFor` builds the image view from the texture's own kind); no slot-level kind or
  format check exists. A search for `isSrgb` in the graphics and vk trees finds only format-name
  mapping in `ContentImages.cpp`.

**Why it matters in 3D terms.** A slot's kind (2D vs cube) and transfer function (sRGB vs linear)
are part of the material schema, not an implementation detail: glTF and every PBR material model
assign them per map. With no check, a cube map in the normal slot builds a `sampler2D` program with
a cube view bound (an invalid Vulkan image-operand pairing), a 2D map with 3-component texcoords
builds a `samplerCube` program with a 2D view, and an sRGB map in the normal slot is sampled as
linear (or a linear base map is not decoded) with no diagnostic. The engine currently cannot make
its own documented promise true.

**Fix shape.** Pick one enforcement home. The material has no diagnostic route, so either
`setTexture` refuses a wrong kind/format through an outcome/exception (the `Camera`/`Texture`
pattern), or the frame-head slot resolution checks kind and format per slot, clears the presence
bit and reports once through `vk.content.material_texture_skipped` (the existing F11 mechanism),
and `variantOf` derives the sampler kind from the material slot rather than the vertex stream.
Whichever is chosen, add the missing acceptance case for a wrong kind and a wrong colour space.
Satisfies `G4` / `G1`; promotes the existing C2 from prose to a check.

### 3.2 F2 (P1) — The asset import boundary cannot carry the engine's material, light or camera vocabulary

**Evidence.**

- `models::Model` holds nodes, mesh entries and materials only (`Model.hpp`); it has no lights and
  no cameras.
- `models::PbrMaterial` holds base colour, emissive, metallic, roughness and opacity only
  (`PbrMaterial.hpp`); it has no texture references, no alpha mode/cutoff, no occlusion and no map
  scale fields.
- `ModelBuilder::makeMaterial` (`MeshLoader.cpp`) reads Assimp ambient/diffuse/specular, shininess,
  opacity, metallic, roughness and two-sided; it reads no emissive key, contains no texture
  accessor call and never reads an image. `ModelBuilder::makeMesh` keeps positions, indices,
  normals, one texcoord set and Vec4 colours; it has no tangent stream.
- `SceneBuild::materialFrom` (`SceneBuild.cpp`) copies base colour, metallic, roughness and
  emissive (forcing the emissive strength alpha to 1) and `sceneFromModel` creates no light; its
  header states that it creates no light. `SceneBuild` is the only model-to-scene hop.
- `Texture2D` has no producer in `src/apps` or `src/plugins` (the demo builds only a `CubeMap` for
  the background, with one mip level); `imageio` is not called from `meshio` or the scene builder.

**Why it matters in 3D terms.** The engine already has a five-slot metallic-roughness material,
three alpha modes, GGX shading and a scene light model, but a glTF/FBX/OBJ asset opened by the
product cannot reach any of them beyond flat factors. glTF 2.0 core materials carry textureInfo for
base colour, metallic-roughness, normal, occlusion and emissive, `alphaMode`/`alphaCutoff`, and
`normalTexture.scale`/`occlusionTexture.strength`; `KHR_lights_punctual` adds directional, point
and spot lights and glTF has cameras. A MeshStudio user sees an untextured, uncutout, single-scale
model, and the product documentation's glTF claim stops at geometry plus four factors. The
"field-for-field PBR" sentence in `SceneBuild.hpp` is true only against the reduced
`models::PbrMaterial`, not against the engine's `Material`.

**Fix shape.** Extend the model material schema (texture references with their sampler/texCoord
identity, alpha mode/cutoff, occlusion, map scalars) and add light/camera records to `Model` (or
state explicitly in the loader result that the format's lighting/cameras are not read, with a
count/cause). Load images through `imageio` and resolve them to `Texture2D`/`Sampler` in
`SceneBuild` or a host helper; fill `Material` slots and `AlphaMode` there. This is the same
"import boundary owns the conversion" rule as review 41 V7 / T87. Satisfies `G5` / `G12`; trades
`G8` (new model fields) for a real consumer the product already claims to support.

### 3.3 F3 (P1) — No path generates a mip chain; the default sampler promises one

**Evidence.**

- `ImageCodec.hpp` states that a decoded image has exactly one mip level and that generating the
  chain above it "is a separate operation this module does not perform".
- `Texture`'s constructor takes `mip_count` and requires each source image to match it
  (`Texture.cpp`); `Texture2D` defaults to `mip_count = 1`.
- No mipmap generator exists in the tree: no `generateMipmap`/blit/level-builder in `src/base/imaging`,
  `src/viz/graphics` or the vk upload path. `ContentImages.cpp` copies exactly the levels the source
  image carries into the image (and the demo's cube map is constructed with `mip_count = 1`).
- `Sampler`'s defaults are linear minification, linear mip interpolation and `max_lod = 1000`;
  `Capabilities::Limits` exposes anisotropy and `lod_bias`, which only mean anything when a chain
  exists.

**Why it matters in 3D terms.** Runtime 3D assets (and glTF files, which do not carry mips) depend
on a loader or upload path to build the chain; without it, minified textures alias badly,
anisotropic filtering is inert, and LOD clamps/bias are dead controls. The sampler vocabulary is
complete, but every real texture is single-level.

**Fix shape.** Add one mip-chain operation in `imaging` (or a `Texture`/upload factory that owns it)
and call it from image-loading helpers; keep the backend upload path copy-only. Decide the default
policy (generate full chain vs explicit `mip_count`) in one place, and add a minified textured case
that asserts the sampled level changes. Satisfies `G1` / `G4`.

### 3.4 F4 (P2) — Picking normals are wrong for mirrored placements and instances

**Evidence.**

- `RayIntersection.cpp`'s `makeTriangleHit` computes `r.normal =
  faceNormal(toWorld(world, a), toWorld(world, b), toWorld(world, c))`; `traverseMesh` passes
  `world * *matrix` for each instance (`:175`). There is no determinant sign check and no use of
  `DrawItem::reversesWinding`.
- Rendering already handles the reflected case: `DrawItem::reversesWinding` flips the front face
  for a negative determinant, and `vnFacingNormal` turns a back-face normal to face the viewer
  (`vine_material.glsl`).
- For `M` with negative determinant, the world-space winding cross product is
  `det(M) · M⁻ᵀ n_local = -M⁻ᵀ n_local`: the pick normal is inverted relative to the authored
  outward normal, while the rendered surface keeps the authored side.

**Why it matters in 3D terms.** Picking returns the normal used for snapping, orientation and
handle placement. A common negative-scale node or instance (`PositionAttitudeTransform::setScale`,
a mirrored matrix) makes the pick disagree with what the user sees; a mirror is also a legal glTF
node transform.

**Fix shape.** Compute the triangle normal in local space and transform it by the inverse-transpose
of `world` (direction transform), applying the same determinant rule the renderer uses; or
explicitly flip when `world.determinant() < 0`. Add a pick case on a mirrored box/instance
asserting the world normal points outward, matching the shading side. Satisfies `G1` / `G6`.

### 3.5 F5 (P2) — Vertex-colour alpha is silently discarded

**Evidence.**

- `builtin_forward.frag` calls `vnAlphaCoverage(vn_surface.alpha, vn_draw.params.x)` before it
  multiplies the base colour, and the `VN_VERTEX_COLOR` branch multiplies only `vn_color.rgb`.
- `builtin_gbuffer.frag` does the same (`vn_surface.base_color *= vn_color.rgb`), so the G-buffer's
  Mask threshold and base colour both ignore vertex alpha. `builtin_depth.frag` never declares a
  vertex-colour input at all, so a shadow pass cannot reproduce a vertex-alpha cutout.
- The loader stores `aiColor4D` colours as Vec4 (`MeshLoader.cpp`), `Geometry::setColors` stores a
  vec4 channel and `ShaderAbi` declares Color as a vec4 attribute; the fourth component is dropped
  only in the shaders.
- In glTF 2.0, `COLOR_0` is linear RGBA and its alpha multiplies base colour (including the
  coverage decision for `MASK`/`BLEND`).

**Why it matters in 3D terms.** Assets that encode leaf cutouts, decals or fade masks in vertex
colour alpha lose that information; Mask content renders with the wrong silhouette, and a depth
pass that ignores vertex alpha casts a solid-quad shadow. The comment "a model's fourth colour
component means what the model says it means" describes an intention the code does not implement.

**Fix shape.** Multiply the vertex alpha into the material alpha before `vnAlphaCoverage` in the
forward and G-buffer stages (keep it distinct from drawable opacity, which stays the magnitude
channel); carry vertex colour in the depth-stage variant if Mask silhouette parity is required;
update the shader note and add a vertex-colour-alpha Mask/Blend case. Satisfies `G4` / `G6`.

### 3.6 F6 (P2) — Ambient lights do not add: the last enabled ambient silently replaces the others

**Evidence.**

- `packLightBlock` (`LightAbi.cpp`, the loop over `LightValue`) writes the single `out.ambient`
  field for every enabled `LightType::Ambient`, so each one replaces the previous. `LightAbi.hpp`
  documents this as "any number of them are represented by one value (the last one wins)".
- `ContentDraw.cpp`'s `packLights` excludes ambient from both the announced and represented typed
  light counts, so a second ambient is not part of the ignored-light difference; there is no report.
- `Scene::addLight` accepts any number of lights, and `LightRig::studio()` adds one ambient as part
  of an ordinary rig; a host adding its own fill on top silently loses one of the two.

**Why it matters in 3D terms.** Lights in a scene are additive; an ambient/environment fill is a
light contribution, not a last-writer-wins slot. glTF `KHR_lights_punctual` has no ambient type at
all, while this engine added one to `LightType` and then gave it a non-additive rule that differs
from every other light kind.

**Fix shape.** Either sum enabled ambient lights into the single packed field (no API change,
preserves additivity) or move ambient out of the light list to a single scene-level value and
report/refuse duplicates; if the last-wins rule stays, at least report an ignored ambient through
the same `ChannelIgnored` half of the block-vs-announced count. Add a two-ambient test. Satisfies
`G1` / `G4`.

### 3.7 F7 (P2) — A spot cone is capped at 85° by the shadow camera, and the setters change the value silently

**Evidence.**

- `Light.hpp` defines `kMaxSpotConeDegrees = 85.0` and says one ceiling has two readers: the lit
  cone and `spotShadowMatrix` (which fits a perspective light camera with an outer-cone-derived
  field of view). A 90° half-angle would need a 180° perspective field of view, which
  `Camera::setPerspective` refuses.
- `Light::setInnerConeAngle` and `setOuterConeAngle` (`Light.cpp`) `std::clamp` to
  `[0, kMaxSpotConeDegrees]` and also clamp one against the other; no error is reported and the
  stored value simply differs from the argument. This is unlike `Camera`/`Texture`, where a domain
  state that cannot exist is refused and changes nothing (`graphics-navigation.md` C7).
- `KHR_lights_punctual` allows `outerConeAngle` up to π/2 (90°); a source spot light between 85°
  and 90° is legal glTF.

**Why it matters in 3D terms.** A light's authored cone is a scene quantity; a shadow-map
implementation should not narrow the light that all shading paths receive. A host or future glTF
importer cannot represent a valid glTF spot at 85–90°, even when it casts no shadow, and reading
the value back gives no clue that it was changed.

**Fix shape.** Give the light its own domain `[0, 90]` with inner < outer (refuse or report an
invalid pair). Let the shadow pass handle a cone it cannot map — use a cube/orthographic light
camera, or report that the shadow is unavailable while still lighting the full cone — instead of
clamping the light. Align light setter validation with the `Camera`/`Texture` rule. Satisfies `G4`
/ `G6`.

### 3.8 F8 (P2) — Material vocabulary lacks glTF's map scalars, and two-sidedness lives only in scene state

**Evidence.**

- `MaterialParameters` (`MaterialValues.hpp`) has base colour, emissive, metallic, roughness,
  occlusion, alpha mode/cutoff and the five slot bindings; it has no `normalTexture.scale` and no
  `occlusionTexture.strength`. `vine_material.glsl` decodes the normal texel directly (`* 2 - 1`)
  and multiplies occlusion by the map's red channel; the `occlusion` factor is a direct multiplier,
  not glTF's `occlusionTexture.strength` blend (`1 + strength * (texel - 1)`).
- glTF 2.0 core defines both `normalTexture.scale` and `occlusionTexture.strength` (default 1).
- `Material` has no `doubleSided` member. `SceneBuild.cpp` imports `models::Material`'s two-sided
  statement by wrapping the leaf in a `StateNode` whose `CullMode` is `None` or `Back`; the material
  asset itself carries no side policy. Replacing the material on a leaf at runtime
  (`Geometry::setMaterial` / `StateNode::setMaterial`) leaves the old wrapper's cull mode in
  force. glTF, Filament and three.js model two-sidedness as a material property.

**Why it matters in 3D terms.** A glTF material with a normal map at reduced strength or an
occlusion map at partial strength cannot be represented, and its rendered result differs from a
glTF reference; a material swap can leave the new material culled as one-sided or drawn two-sided
according to the old material. `graphics-material.md §2.1`'s "glTF 2.0 core vocabulary" claim is
accurate for factors and slots, but not for these two map scalars or the side policy.

**Fix shape.** Add `normal_scale` and `occlusion_strength` to `MaterialParameters`, the material
block ABI and `vine_material.glsl` (with instance override items). Decide the two-sided home:
preferred is a material field that resolves into the draw's cull state unless a `StateNode`
explicitly overrides it; the alternative is keeping cull as state and documenting that a material
swap must update the state (with a helper that does it). Either choice gets a material-swap test.
Satisfies `G1` / `G4`; `G13` argues for putting the material-owned fact on the material.

### 3.9 F9 (P3) — `kMaxLights` is "one number", but the shading loops hardcode 8

**Evidence.** `LightAbi.hpp` says `kMaxLights` is the one statement of capacity and that raising it
is one edit here and one in the GLSL; `EmbeddedShadersTest.cpp` checks the declared array lengths
against it. `builtin_forward.frag` and `builtin_deferred_lighting.frag` both contain `for (int
vn_i = 0; vn_i < 8; ++vn_i)`, and the test does not read the loop bounds.

**Why it matters.** Raising `kMaxLights` would enlarge the block and the declared arrays while the
shaders still shade only the first eight slots, with no failing gate. It is a small but exact
example of the one-number rule not covering all of its consumers.

**Fix shape.** Generate the bound from the same constant (a shader define substituted at build
time) or add the loop bound to the existing embedded-shader assertion. Satisfies `G6` / `G11`.

## 4. Architecture, concepts and API assessment

These are judgement calls and observations, not defects with a failing case.

- **Frame compiler vs render graph.** The pass declaration -> compile -> frame-description pipeline
  is coherent at today's pass counts and keeps barriers where they belong. The review-41 defects
  (store/load derivation across passes, transient identity/shape, logical vs device extent) were
  exactly the class a declared-order frame compiler can hide; they were fixed, but the boundary
  stays one to watch. The design page already states the revisit trigger (`graphics-frame-pipeline.md
  §2.12`); an implicit render graph should not be added before a consumer needs derived lifetimes.
- **Shadow metadata on `RenderTarget`.** `graphics-rendering.md §2.7` puts the shadow identity and
  light view-projection on the target (`setShadowOf`, `setProducerViewProjection`) and the target
  holds the `Light`. That gives one home and makes the backend's shadow lookup unambiguous today,
  but it is a shadow concept on a generic resource: one target cannot be two lights' shadow map,
  and a depth target shared for other uses carries metadata that belongs to a view. Revisit when a
  second shadow caster or per-light shadow maps land (S6/S11); the cleaner long-term home is a
  shadow view/input value passed with the pass rather than a field on the image.
- **`SceneView` is a facade, not a pure 3D view.** It owns camera, scene, manipulator, input
  routing, tool activation, chain adoption and surface binding (`SceneView.hpp`). The frame-level
  `View` value (`CameraSnapshot` + viewport + layer mask) and `PassDesc` remain clean without it,
  so headless/multi-view hosts can bypass the facade; the cost is that a custom interactive host
  either accepts all of `SceneView` or reimplements aspect/chain plumbing. Acceptable for the
  current app shell; revisit when a second interactive host (or a split viewport) needs a different
  input policy.
- **Image nouns and render-to-texture.** `Texture` (imported sampled image), `ImageRef` (produced
  target + attachment), `ImageInput` (pass input declaration) and `ImageSource` (resolved input)
  are distinct for good lifetime reasons. There is deliberately no bridge from a produced target to
  a material slot (`Texture.hpp` says the two are not interchangeable today). That blocks planar
  reflections, dynamic decals, runtime environment baking and any material that samples a previous
  pass through the built-in PBR path. Trigger-gated on the first such effect; the seam is already
  the `ImageSource`/texture vocabulary.
- **Terminology collisions.** `BuiltinPipeline` / `PipelineRecipe` name a pass-set product while
  `PipelineKey` / `ProgramVariant` name the GPU pipeline state; `SceneView` and `View` both say
  "view" at different layers. The design pages define both pairs, but a host reading only the
  headers can conflate them; the guide should state the two axes explicitly. No rename is proposed.
- **Perspective camera.** The orthographic window carries all four bounds, so off-centre/tiled
  orthographic pictures are expressible; `setPerspective` has only `fovy` and `aspect`, and
  `CameraMirror` is an orientation/HUD helper. A lens-shift or asymmetric perspective frustum
  (stereo VR, tiled projection, architectural shift) has no spelling. Trigger-gated; a
  `setPerspectiveWindow(left, right, bottom, top, near, far)` or an explicit frustum value would
  fit the existing validation rule.
- **Host shader contract.** The push range intentionally carries two matrices and no time, camera
  position, viewport or inverse view (ADR-2026-11-26). Built-in PBR works; a host-written shader
  wanting common 3D quantities has no channel. Keep the boundary, but record the trigger: the
  first custom effect that needs time or camera/viewport data should extend the contract, not
  smuggle values through `VineDrawBlock`'s reserved words.

## 5. Previously recorded 3D gaps (not repeated as findings)

Still open and unchanged: `T86` image-based lighting (a metallic surface without direct light is
black), `T87` unitless light intensity and `1/(d²+1)` attenuation vs glTF candela/lux, `T85` orbit
zoom floor / default near-far, `T88` stencil and user clip planes, `S6` point/cube shadows, `S11`
soft shadows / fitted shadow frustum / cascades, `S9` deferred-edge smoothing, `T7` node lights and
per-draw light selection, `T6` scene update traversal, `T76` derived normals, `T77` import failure
causes, `T90` up-axis reporting. Also still true: the derivative tangent basis under mirrored UV
islands is a stated approximation (`graphics-material.md §9.2`), the diffuse lobe carries no `1/π`,
there is no tone mapping/exposure, and off-screen 8-bit targets are linear data formats while the
window store applies sRGB.

## 6. Backlog candidates

Added to `../backlog/graphics.md` as `T108`–`T116` (section 2.11), one trigger-gated row per
finding above:

| Row | Finding | First trigger |
|---|---|---|
| T108 | F1: material texture-slot kind/format contract has no enforcement | a material slot receives a texture whose kind/format disagrees, or a host needs the promised slot diagnostic |
| T109 | F2: asset import cannot carry textures, alpha mode/cutoff, occlusion, lights or cameras | a textured/cutout/lit glTF or FBX asset is opened in a product and differs from its source |
| T110 | F3: no mip-chain generation path | the first textured asset is minified on screen, or anisotropy/LOD quality is promised |
| T111 | F4: picking normal under reflected transforms | a mirrored node or instance is picked for snapping/orientation |
| T112 | F5: vertex-colour alpha is discarded | a COLOR_0 alpha asset is cut out/blended, or a vertex-coloured Mask material is used |
| T113 | F6: ambient lights replace rather than add | a scene adds a second enabled ambient light |
| T114 | F7: spot cone 85° cap and silent clamp | a spot with outer cone > 85° (valid glTF) is authored, or a non-shadowing spot needs it |
| T115 | F8: normal/occlusion map scalars and two-sided ownership | a textured material uses non-default map strength, or a material is swapped on an imported leaf |
| T116 | F9: light loop bound hardcodes 8 | `kMaxLights` is raised or another shader copies the loop |

## 7. References

- Design: `.ai/design/graphics-material.md`, `graphics-scene.md`, `graphics-rendering.md`,
  `graphics-navigation.md`, `graphics-frame-pipeline.md`, `graphics-shader-params.md`,
  `graphics-content-lifecycle.md`, `vk-backend.md`.
- Code: `src/viz/graphics/src/{Material,ProgramVariant,SceneBuild,RayIntersection,LightAbi,Light,Texture}.cpp`,
  `src/viz/graphics/sdk/vine/graphics/{Material,MaterialValues,Light,LightAbi,RenderTarget,SceneView,Texture,Camera,CameraMirror}.hpp`,
  `src/viz/graphics/shaders/{vine_material,vine_alpha,builtin_forward,builtin_gbuffer,builtin_depth}.{glsl,frag}`,
  `src/plugins/gfx_backend_vk/src/internal/{ContentCaches,ContentImages,ContentDraw,Device}.cpp`,
  `src/base/models/sdk/vine/models/{Model,PbrMaterial}.hpp`,
  `src/loaders/meshio/src/MeshLoader.cpp`,
  `src/loaders/imageio/sdk/vine/imageio/ImageCodec.hpp`.
- Prior passes: `graphics-2026-11-25-review-11.md` (3D conventions), `graphics-2026-12-02-review-41.md`
  §5 (industry gaps), `graphics-2026-12-03-review-42.md` (import up-axis), `graphics-2026-11-26-review-17.md`
  (face orientation / picking).
- Decisions: `ADR-2026-11-26-host-program-contract-is-the-push-range.md`,
  `ADR-2026-11-13-one-engine-one-surface.md`.
- Backlog: `.ai/backlog/graphics.md` `T108`–`T116`; `S6`, `S9`, `S11`, `T6`, `T7`, `T76`, `T77`,
  `T85`–`T88`, `T90`.
