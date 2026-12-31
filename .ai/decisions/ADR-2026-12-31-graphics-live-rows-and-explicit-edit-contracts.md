# ADR-2026-12-31: Scene queries read live rows; edit contracts throw instead of guessing

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-scene.md` §2.6 / F15 / F25 / N3, `../design/graphics-geometry.md` §2.5 / 2.6 / F17 / F25 / N1 / N2,
  `../design/graphics-content-lifecycle.md` §6.5 / T10, `../decisions/ADR-2026-12-31-geometry-shape-setters-announce-their-revision.md`;
  `src/viz/graphics/src/ScenePublisher.cpp`, `SceneRows.cpp`, `SceneWalk.hpp`, `RayIntersection.cpp`, `Picker.cpp`,
  `Node.cpp`, `Geometry.cpp`, `Primitive.hpp`, `DerivedStreamCache.cpp`; `src/base/core/sdk/vine/Buffer.hpp`,
  `src/base/models/sdk/vine/models/Shape.hpp`.

## Background

A holistic review found two kinds of design debt left by the incrementally built caches and edit APIs:

1. **Scene queries had a second derived cache.** Collection and bounds read the scene's baked rows, whose boxes are
   refreshed from node announcements and from the watched position/instance buffers. Picking (the scene ray/line
   queries and the region query) instead walked the node graph and pruned with `Node::cached_bounds_`, whose key was only
   `bounds_stamp_`. A `Buffer::edit()` advances the buffer revision and moves the latest geometry box, but it cannot
   advance a node stamp, so a new position or instance could lie outside the cached container box and be culled before
   the geometry query ran. `setInstanceTransforms()` worked around this by re-announcing the content epoch when called
   with the unchanged slice, creating a second announcement path for bytes.
2. **Invalid edits were handled by a mixed bool/counter protocol.** `Geometry::setPrimitive` returned `void` and counted
   ignored calls in `ignoredPrimitiveEdits()`, `setInstanceTransforms` returned `bool` for both "no such primitive" and
   "malformed slice", and `setInstanceTransforms`/`setInstanceCount`/`clear*` mixed `bool` with `void` setters. The
   callers could not tell a no-op from a refusal, and the graph carried a diagnostic counter for a host contract error.
   The same shape appeared in `Geometry::setRevision`, `Buffer::setRevision` and `Shape::setRevision`: they accepted a
   lower revision even though every table keys identity by `(id, revision)`, so a lowered report reused an identity
   that had already named another value.

## Decision

### 1. Scene geometric queries read the scene's live rows; node container boxes are not a cache

- `ScenePublisher::liveRows()` exposes the current baked rows for geometric queries; `detail::SceneRows::liveRows()`
  forwards to it as the internal door. It calls `ensureRows()`, which refreshes rows from the change feed and watched
  buffers even inside an edit batch (the batch holds the publication back, not geometric queries). `ensureRows()` now
  catches a batch-refreshed table up after `endEdit()` by comparing the visible-row generations with the published
  version, without republishing on an epoch-only edit inside a hidden subtree.
- `detail::walkPickableRows()` walks those rows; `RayIntersection::intersectScene` / `intersectSceneAll` /
  `intersectSceneLine` and `Picker::pickRegion` use it. The row's folded opacity, resolved layers, world matrix and world
  box are the collection's own values, refreshed once. No node owns a subtree-box cache: `Node::cached_bounds_`,
  `bounds_stamp_` and `Node::invalidateBounds()` are removed; `Node::announceContentChange()` is the one node edit
  announcement, and `Node::subtreeBounds()` computes the current union on demand for direct callers.
- `Geometry::setInstanceTransforms()` with an unchanged slice is a true no-op. The geometry shape revision and content
  epoch do not move for that call; a byte edit reaches bounds and picking through `Buffer::Edit` / the watched buffer
  revision and the live rows.

### 2. Revision reports are monotonic

`Geometry::setRevision()`, `Buffer::setRevision()` and `Shape::setRevision()` keep their signatures but refuse a value
lower than the current revision with `std::invalid_argument`; reporting the current value is a no-op. `bumpRevision()`
stays the safe forward step. This closes the previously open report-lowering hole at the SDK boundary instead of
leaving it to every backend table to detect.

### 3. Invalid geometric edits throw; the setters return void

- `Geometry::setPrimitive()`, `setInstanceTransforms()`, `setInstanceCount()`, `clearInstanceCount()` and
  `clearInstanceTransforms()` return `void`. An index at or past `primitiveCount()` throws `std::out_of_range`.
- `Primitive::setInstanceTransforms()` returns `void` and throws `std::invalid_argument` when the slice does not start
  on or cover whole 16-scalar instance matrices. A null slice clears the stream and its count, as before.
- Assigning the same primitive, slice or count remains an idempotent no-op. `ignoredPrimitiveEdits()` and its counter
  are deleted. No universal `bool` or generic outcome was introduced: exceptions are for host contract violations, while
  runtime answers with different caller moves keep their dedicated outcome values (`PlanResult`, `ChainOutcome`, ...).

### 4. One stream identity, and one empty-channel definition

- `Geometry`'s per-object `LocalBoundsCache` and `TriangleIndexKey` drop `geometry_revision`; they key the exact stream
  identity (buffer + revision + slice + stride, indices + topology). Editing an unrelated primitive or channel no longer
  invalidates a box or pick tree for the same stream.
- `DerivedStreamCache`'s local-bounds and tree keys drop derived duplicate fields (`first_vertex`, `vertex_count`,
  `first_index`, `index_count`): the buffer revision closes over buffer growth, so the raw slice is the identity.
- `AttributeChannel::empty()` includes a zero component count, and `Geometry::addBuffer()` treats an empty channel as
  removing that location. `hasBuffer()` / `has*()` therefore answer whether usable data is attached; a null or empty
  channel is absent, matching the stated contract.

## Rejected options

- **Update the node bounds stamp from `SceneChangeFeed` on every buffer edit.** Rejected: it keeps two derived box
  caches for one scene (a hidden ordering dependency between the publisher and the node graph) and does not help direct
  queries; scene queries already have the one authoritative row table.
- **Keep the `ignoredPrimitiveEdits()` counter and add `bool` returns.** Rejected: a bool collapses `no-op`,
  `missing primitive` and `malformed slice` into two answers, and callers cannot recover a reason; a generic outcome
  loses the specific move too. The contract is host input, so `std::out_of_range` / `std::invalid_argument` is the
  clearest answer.
- **Keep same-slice `setInstanceTransforms` re-announcing the content epoch.** Rejected: it made a setter announce
  bytes that belong to `Buffer::revision()`, and the scene's live rows already refresh from the watched buffer.

## Consequences

- Scene picking and region selection use the same live rows as collection and bounds; a `Buffer::edit()` moving
  positions or instance transforms is visible to the next pick and to `Scene::boundingBox()` without any extra call.
- `Node` loses its container bounds cache and `Node::invalidateBounds()`; public callers use `announceContentChange()`.
  `NodeCacheStats` keeps only the layer-cache counter.
- `Geometry` / `Primitive` mutators are simpler: successful edits mutate by value, invalid indices/slices throw, and
  no-op edits stay quiet. `setRevision()` on `Geometry`/`Buffer`/`Shape` cannot lower the counter.
- The ABI surface moves (public declarations and private layout of `Node` / `Geometry` / `Primitive`), so
  `VN_RENDER_BACKEND_ABI_VERSION` moves to 44u with a new baseline line.
- `models::Shape` setters still leave revision advancement to their holder (backlog T122); this batch only makes its
  explicit report monotonic.

## Amendment 2026-12-31: layout commits answer `PlanResult`

Following the outcome rule ("a caller that cannot act on a reason does not receive it"), `PassChain::resize`,
`SceneView::resize` / `setChain` / layout forwarding, and `RenderArea::resize` now return `PlanResult` (`Applied` /
`Invalid` + problems / `Refused` + refusal) instead of the five-state `ChainOutcome`: a layout commit cannot answer
`NotStated` or `CannotExpress`, so those two states were unreachable surface. Chain edit verbs that can express a
style or name a missing row keep `ChainOutcome`.

## Amendment 2026-12-31: model shape revisions and layer counter name

Backlog T122 is closed: `models::Shape` value setters now bump their own revision (with `BrepShape` documented as the
producer-reported exception), and `Mesh::set*Buffer()` throws on a contract violation instead of returning `bool`
(`ADR-2026-12-31-models-shape-setters-announce-their-revision.md`). `NodeCacheStats` / `Node::cacheStats()` are
replaced by `Node::layerUnionRecomputeCount()` (`ADR-2026-12-31-value-equality-and-host-boundary-validation.md`), moving
`VN_RENDER_BACKEND_ABI_VERSION` to 45u because `Node` is in the backend contract closure.

## Amendment 2026-12-31: the scene box joins the same rows

`Scene::boundingBox()` now reads `SceneRows::liveRows()` too, and the node layer-union cache and process-wide layer
epoch it used have been deleted (`ADR-2026-12-31-scene-box-reads-live-rows.md`). The per-object and scene stream caches
also share one `detail::ChannelStreamIdentity` / `DrawStreamIdentity` definition
(`ADR-2026-12-31-stream-identity-is-one-value.md`). Backend ABI moves to 46u.
