# ADR-2026-12-19: what derives vn::Object

- Status: accepted
- Date: 2026-12-19
- Related: `../design/graphics-architecture.md` 2.24, `../design/graphics-scene.md` 2.10,
  `src/viz/graphics/sdk/vine/graphics/{Camera,Light,RenderPass,RenderTarget,RenderEngine,PassChain,ImageRef,RenderBackend}.hpp`

## Background

`vn::Object` is the metatype base: it supplies the type descriptor (`getType()` / `desc()` / `isKindOf()`),
the `obj_cast<T>` dispatch and the generic `Object*` channels (`PassChain::addOverlay`,
`RenderDevice::releaseContent`, `DocumentManager::open`, `EventBus`). It owns nothing: a shared object's
lifetime is its `sptr` control block (`../design/base-shared-ownership.md`).

In the graphics SDK every content and host class derived `Object` by convention, from the earlier object
model. `Camera` raised the question of whether that base is needed. The tree answers no for it: there is no
`obj_cast<Camera>`, no `Camera::desc()` / `getType()` / `isKindOf` call, no `Object*` channel that accepts a
Camera, no virtual member of its own and no subclass. The same check on the other closed SDK types found the
same absence: `Light`, `RenderPass`, `RenderTarget`, `RenderEngine`, `PassChain`, `ImageRef`, `RenderBackend`.

What does keep a consumer: the `Node` family (`Group`, `StateNode`, `Geometry`, `AutoTransform` - the scene
walk's `obj_cast`), `MaterialValues`, `Texture`, `ShaderProgram` (`releaseContent`'s `obj_cast`), the overlays
`AxisGizmo` / `FpsOverlay` (`PassChain`'s `Object*` content and its `obj_cast`), and `Scene` (subclassed by
`detail::Backdrop`, which `BuiltinPipeline::setBackgroundMap` reaches by `dynamic_cast`).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep every content type on `Object` | Uniform base for the content world; a future inspector can take `Object*` | `G8`: no consumer for the closed types; `G12`: the base tells a reader that dispatch and subclassing exist when they do not; a vptr and a `VN_OBJECT_META_DECL`/`IMPL` pair per type |
| B. Remove `Object` from `Camera` alone | Smallest diff; answers the question that was asked | `G6`: `Light`, `RenderPass`, ... keep the same unused base and the rule stays unwritten |
| C. `Object` only where the runtime type is queried or the object travels as `Object*` | One rule with a consumer behind every derivation (`G1` / `G8`); closed types become plain classes | Public API + ABI change: eight SDK classes lose a base and their metatype; every one is in the backend contract closure, so `VN_RENDER_BACKEND_ABI_VERSION` moves to 35u |

## Decision

Option C. A graphics class derives `vn::Object` when its runtime type is queried (`obj_cast`, `getType()` /
`desc()` / `isKindOf`, or a `dynamic_cast` from a base) or when it is handed through a generic `Object*`
channel; virtual dispatch alone does not call for it (`CameraManipulator`, `PresentTarget`,
`RenderFrameExecutor`, `RenderBackendFactory` are plain polymorphic classes).

Removed from `Object`: `Camera`, `Light`, `RenderPass`, `RenderTarget`, `RenderEngine`, `PassChain`,
`ImageRef`, `RenderBackend` - each also loses its `VN_OBJECT_META_DECL` / `VN_OBJECT_META_IMPL` pair and its
`<vine/Object.hpp>` include where nothing else needed it. Kept: the `Node` family, `MaterialValues`, `Texture`,
`ShaderProgram`, `AxisGizmo`, `FpsOverlay`, and `Scene` (its `Object` base is what makes
`dynamic_cast<detail::Backdrop*>` legal).

The rule lives in `../design/graphics-architecture.md` 2.24; the two stale comments that still named the
removed `RenderPass::setCamera` (`DrawListMemo.hpp`, `EngineCompile.cpp`'s `engine.screen.no_camera` sentence)
and the `SceneView::setCamera()` row in `graphics-architecture.md` §4.4 are corrected in the same batch.

## Consequences

- Good: every `Object` base in the graphics SDK answers a reader's question ("who casts this?"), the closed
  types lose a vtable and a metatype descriptor, and a new content type's base is now a decision with a rule
  and a reason rather than a habit.
- Bad / cost: `VN_RENDER_BACKEND_ABI_VERSION` moves 34u -> 35u; a host outside the tree that held one of these
  types as `Object*` or called `getType()` on it stops compiling (no in-tree caller did).
- Trigger: when a closed type gains an `obj_cast` / `getType()` consumer or is passed through an `Object*`
  channel, it derives `Object` again in the batch that adds the consumer (`G8`).

## Evidence

- No `obj_cast<...>` or `Object*` hand-off names `Camera`, `Light`, `RenderPass`, `RenderTarget`,
  `RenderEngine`, `PassChain`, `ImageRef` or `RenderBackend` (`grep -rn 'obj_cast<' src tests`).
- `tests/test_graphics/ObjectFamilyTest.cpp` pins the rule per type with `static_assert`s and checks that the
  kept metatype chain still answers `obj_cast`; `tests/test_graphics` and `tests/test_vk` are green.
- `python3 scripts/check_backend_abi.py`: 0 findings at revision 35u; the baseline line is in
  `scripts/backend_abi_baseline.txt`.
