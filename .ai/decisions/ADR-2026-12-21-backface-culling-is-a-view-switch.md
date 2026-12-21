# ADR-2026-12-21: backface culling is a view switch, stated on the pass and the style

- Status: accepted (specified 2026-12-21; implemented 2026-12-21, backlog `T119`)
- Date: 2026-12-21
- Related: `../design/graphics-scene.md` (§2.3, §2.13, §3.1 F11, §4.2, §8), `../design/appfw-render-view.md` (§2.2, §2.5, §2.8, §3.1.7 F7, §5 C7, §8), `../design/graphics-material.md` §2.13, `PassDesc.hpp`, `StateResolution.hpp`, `ViewerOptions.hpp`, `PassChain.cpp`, `Viewer.cpp`

## Background

The engine already states culling as CONTENT state: `RenderState::cullMode` / `StateNode::setCullMode()` (subtree
override) and `Material::setDoubleSided()` (optional; false -> `CullMode::Back`, true -> `None`, imported from glTF
`doubleSided`) resolved by `DrawItem::applyMaterialSides()`. The engine default is `CullMode::None` (a tessellated B-rep
face or a sheet is a surface on both sides, `graphics-scene.md` §2.13). The vk backend states the resolved value as
dynamic state (`vkCmdSetCullMode`, emitted only when it changes), and a mirrored placement flips the front face
(`vkCmdSetFrontFace`).

A file that states no side (STL: no `AI_MATKEY_TWOSIDED`) arrives with `double_sided` unset and therefore draws with
`CullMode::None` in every view. On a closed solid that pays differently from what the default was chosen for: the forward
fragment stage calls `vnAlphaCoverage`, whose SPIR-V carries a `discard` (the Mask branch), so early depth test is not
guaranteed to run before shading; with triangles in file order (STL) back faces can run the full lit BRDF before the depth
test rejects them. Every viewport-class tool offers the opposite answer as a VIEW option (Blender's
`View3DShading.backface_culling`, MeshLab's / Maya's viewport backface culling) while the material's `doubleSided` stays
the content default.

The pass side already has the vocabulary for viewing switches: `PassRenderState` carries `depth` (policy), `polygonMode`,
`pointSize`, `lineWidth` and `topology` (overrides that beat content), and `ViewStyle` carries a field per `PassDesc`
fact (`mode` -> `program` + `state.polygonMode`, overlay visibility -> `enabled`). It has no cull item.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Content-only: MeshStudio wraps the model root in a `StateNode(CullMode::Back)` or sets `double_sided` on its fallback material | No framework change; the content-level vocabulary already exists | A view choice written into the scene / document; open or scanned STL meshes would lose faces; toggling means mutating content and the material is shared; no other view or host gets the switch |
| B. A pass override plus a style field (this ADR): `PassRenderState::cullMode` (`std::optional<CullMode>`) and `ViewStyle::cull_backfaces` | One rule in the existing priority table (`pass override > content > defaults`); zero-rebuild switch through `Viewer::setStyle`; the vk backend needs no change; works for every viewer and every host | A view switch beats content-authored cull state (including `doubleSided` and `CullMode::Front`) - documented and matching viewport culling in peers |
| C. A global app setting outside the viewer (`ViewerOptions` / application config) | One place per app | Not per view; two views cannot differ; bypasses the chain that owns the picture |
| D. A new `ShadingMode` enumerator per culling state | No new type | Combinatorial with the existing modes; culling is an orthogonal pass state, not a picture mode (ADR-2026-12-03's rule that a style field is one `PassDesc` member) |

## Decision

1. **`PassRenderState` gains `std::optional<CullMode> cullMode`** - the same override semantics as `polygonMode`: unset =
   "this pass has no opinion" (the content's authored cull mode applies, default `None`); set = every command the pass
   draws resolves to that mode. `resolveRenderState` folds it with the same `take` as `polygonMode`, at the override end
   of the table.
2. **`ViewStyle` gains `bool cull_backfaces{false}`** - the picture pass' `state.cullMode` is `CullMode::Back` when true
   and RESET (unset, not `None`) when false. The mapping lives in the one style -> `PassDesc` mapping
   (`PassChain::pictureDeclaration` / `PassChain::restyle`), and `Viewer::setStyle` states the difference as ONE plan like
   the mode (`Viewer.cpp` `styleChain`), so the switch never builds or allocates.
3. **The override lands on the picture's GEOMETRY passes** (see the amendment below; the original wording was "the
   picture pass only"): the picture pass itself when it draws geometry (`DrawKind::Scene` - the forward picture),
   otherwise the chain's `PassStage::Geometry` Scene passes (the deferred G-buffer). Depth / shadow passes state their
   own `PassRenderState` and keep the content's cull mode (a shadow map's two-sided record is orthogonal to how the
   picture is viewed; a single-sided thin caster must not lose its shadow), and a Fullscreen pass never carries a cull
   override (`Plan` refuses one, `FieldUnusedByKind`).
4. **No backend change**: the vk backend already reads `resolved.state.cullMode` and emits `vkCmdSetCullMode` as dynamic
   state (only when the value differs); a mirrored draw keeps its `vkCmdSetFrontFace` flip, so `Back` culls the AUTHORED
   back face in every view.
5. **The UI switch** is a style command beside the shading-mode commands in `app_shell` (`StyleCommand` family): it sets
   `ViewStyle::cull_backfaces` through `Viewer::setStyle`, and the checked state reads the live chain's
   `PassChain::cullBackfaces()` (falling back to the stored style when no chain exists, the live-chain rule of
   `appfw-render-view.md` §2.9).

## Consequences

- Good: a viewer switch with zero rebuild and no new mechanism (`G8`); the rule stays one (`G1`: the style mapping in
  `pictureDeclaration`, the resolution in `resolveRenderState`, the state in the backend's existing dynamic state) and
  `G14` (a view fact is a pass / style value, not scene state).
- Bad / cost: while set, the override beats content-authored culling - a two-sided sheet or a `CullMode::Front` content
  draw is drawn single-sided; the semantics are documented as the viewport switch's. `PassRenderState` is in the backend
  contract closure, so `VN_RENDER_BACKEND_ABI_VERSION` moves with the layout change (`StateResolution.hpp` is in the
  closure) and the baseline line is appended.
- Trigger (when to reopen): none expected; the semantics are the peers' viewport switch. If a product needs a tri-state
  or its own style field, add a further `ViewStyle` field mapping to the same `PassRenderState` item.

## Evidence

- `src/viz/graphics/sdk/vine/graphics/RenderState.hpp` (`CullMode`, `RenderState::cullMode`), `StateResolution.hpp`
  (`PassRenderState`, `ResolvedRenderState::cullMode`), `StateResolution.cpp` (`resolveRenderState`)
- `src/viz/graphics/src/StateNode.cpp`, `DrawItem.cpp` (`applyMaterialSides`), `src/loaders/meshio/src/MeshLoader.cpp`
  (`AI_MATKEY_TWOSIDED`)
- `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp` (`recordCallState`: `vkCmdSetCullMode`, `vkCmdSetFrontFace`),
  `StateMapping.hpp` (`cullMode`, `frontFace`)
- `src/viz/graphics/shaders/builtin_forward.frag` + `vine_alpha.glsl` (`discard` in `vnAlphaCoverage`)
- `src/viz/graphics/src/PassChain.cpp` (`pictureDeclaration`, `restyle`), `src/fw/appfw/src/gui/Viewer.cpp`
  (`styleChain`), `src/fw/appfw/sdk/vine/appfw/gui/ViewerOptions.hpp` (`ViewStyle`)
- `src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp` (the fallback grey material sets no `double_sided`;
  the overlay `StateNode` sets layers + polygon offset only)
- measurement on `F:\parts\dvsxcv.stl` (MeshStudio, interactive, 2026-12-21): wireframe / unlit ~90 fps, lit ~50 fps,
  both feeding the same vertex stage - the fragment stage is the frame's limiter, which is the part a closed solid's
  back faces pay (the forward fragment's `discard` keeps early-Z unguaranteed)
- `../design/graphics-scene.md` §2.13 / §9.2, `../design/graphics-material.md` §2.13, `../design/appfw-render-view.md`
  §2.5 / §2.8

## Amendment (2026-12-21, implementation)

- **Why decision 3 changed to the picture's geometry passes**: the deferred picture pass is a FULL-SCREEN pass
  (`deferred_lighting` / `present`), and `recordFullscreen` applies `resolved.state.cullMode` to its one generated
  triangle - whose winding is a BACK face under `StateMapping::kFrontFace`, so a cull override there would have removed
  the whole deferred picture while culling no geometry. The switch therefore lands on the passes that rasterise the
  viewed content's geometry: the picture pass when it is a `DrawKind::Scene` pass (the forward picture), otherwise the
  chain's `PassStage::Geometry` Scene passes (the deferred G-buffer). `Plan` refuses a cull override on a Fullscreen
  pass (`FieldUnusedByKind`, like `topology`), and `PassChain::cullBackfaces()` answers from the same targets. Depth /
  shadow passes, the background and the overlays keep the content's cull state as decided.
- **Names landed**: `PassChain::restyle(ShadingMode, bool cull_backfaces, span<const PassDesc> rows)` states the whole
  style in one plan; the private `restylePicture` is the one implementation, and `setShadingMode` (mode alone) passes
  `std::nullopt` so a host picture pass' authored cull state survives. `Viewer::styleChain` diffs `cullBackfaces()` and
  calls `restyle` whenever the mode OR the cull switch moved. The ribbon command is `ToggleBackfaceCullingCommand`
  (`toggle_backface_culling`, icon `backface_culling.svg`); the checked provider is `isBackfaceCullingEnabled()`.
- **ABI**: `VN_RENDER_BACKEND_ABI_VERSION` 38u -> 39u together with the T118 `VineDrawBlock` growth in the same batch;
  `scripts/backend_abi_baseline.txt` carries `39 58751b196952d4e6526198d616c814208ab9ac9df7684009f2e8c911ceb94d5c`.
- **Measurement**: the MeshStudio A/B fps comparison on `F:\parts\dvsxcv.stl` was not re-run in this batch (the fps
  readout needs an interactive window); the earlier measurement (lit ~50 fps vs unlit / wireframe ~90 fps with the
  same vertex stage) remains the reason the fragment stage is the limiter a closed solid's back faces pay for.

## Amendment (2026-12-21, review round)

- **A full-screen picture keeps its declaration on every restyle**: `pictureDeclaration` now returns a non-`Scene`
  picture row unchanged. Before this, a deferred chain's `restyle(Lit, …)` (reached by the cull switch) ran `Lit`'s
  "clear the program override" step on the full-screen lighting / present pass - its `program` IS its only shading,
  so the pass answered `engine.screen.no_program` and the deferred picture stopped drawing. `Plan`'s
  `FieldUnusedByKind` on a Fullscreen cull override is unchanged (a full-screen pass still never carries one).
  Witness: `PassChainTest.ACullSwitchOnAFullScreenPictureCullsTheGeometryAndKeepsThePictureProgram`.
- **One style value, one ask**: the picture's style is `vn::graphics::PictureStyle` (`mode` + `cull_backfaces`,
  compared by value; `PictureStyle.hpp`). `PassChain::restyle(const PictureStyle&, rows)` states it;
  `PassChain::style()` answers it and replaces `PassChain::cullBackfaces()` (a single bool question beside it).
  `Viewer::styleChain` diffs `chain.style() != PictureStyle{...}` once.
- **One cull target answer**: `PassChain::cullTargets()` resolves the target pass handles once; `style()` reads and
  `restylePicture()` states through it (removing the name-then-look-up double resolution, whose null-pass arm read
  a missing node as "already culled").
- **Plan witness**: `PlanTest.AFieldTheKindDoesNotReadIsRefused` covers the Fullscreen cull-override refusal.
