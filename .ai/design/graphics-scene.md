# graphics scene graph: nodes, state, collection, layers, picking

> **Status**: current (the relation between collection and snapshots is in `graphics-threading.md` §2.2; the backface-culling pass override, §2.13 / §4.2, is specified 2026-12-21 and landed with `T119`)
> **Last verified**: 2026-12-28
> **Scope**: strict tree, state folding, collection memo, layers and picking.
> **Sources**: `Node.hpp` / `Group.hpp` / `StateNode.hpp` / `RenderState.hpp` / `StateResolution.hpp` /
> `Scene.hpp` / `Camera.hpp` / `RayIntersection.hpp`; the derived half lives in `src/viz/graphics/src/ScenePublisher.hpp`.
> **Backlog**: `../backlog/graphics.md`

## 1. Overview

### 1.1 Problem and background

This file defines the current design of the graphics scene graph: nodes, state, collection, layers and picking: first the objects and their boundaries, then features, interfaces, constraints and acceptance.

### 1.2 Goals

- Turn §2's design points into §3's features, §4's interfaces and §8's acceptance.
- Keep "what it is now" separate from "why it was decided that way": the reasons are in §2/§7, history is in git.

### 1.3 Non-goals

- This file does not repeat the full signatures from the headers; an interface gives the contract and a pointer only.
- This file keeps no closed history or per-round review records.

### 1.4 One-paragraph conclusion

> A strict tree + folding where the nearest declaration wins; collection is a pure function, the memo is driven by the root subtree epoch;  picking is a mechanism, selection is business.

## 2. Design Points

2.1 **Strict tree**: `Group::addChild` detaches from the old parent automatically and refuses cycles; in one traversal a node has exactly one world matrix.
2.2 **Folding rules fixed**: visibility is a hard gate, opacity multiplies, layer and drawOrder follow nearest declaration wins, state overrides per item.
    The gate is absolute on both sides of the publication boundary: a hidden node states no row, and the SCENE's own
    `setVisible(false)` empties the rows a publication is built from - so the collection, the box, the ray walks and the
    picture a frame draws all answer "nothing", while nothing is released (review 22 `Z29`).
2.3 **State has one resolution point**: `resolveRenderState(authored, pass, data_topology, transparent)` is the one
implementation of the priority table (`pass override > content > defaults`), and it answers the effective
assembly beside the state. The pass' side of that table is ONE value (`PassDesc::state`, the `PassRenderState` the
frame carries - `graphics-architecture.md` 2.22 / 2.23), so the three layers the function folds are three values rather
than a value and a scatter of fields. `transparent` is `DrawItem::isTransparent()`'s answer - the same question the sort asks - and it
is an INPUT rather than a post-step because transparency is blending's second source: a draw in the transparent queue that
authored no blend gets the default pair enabled, while an authored `enabled = false` keeps its word (review 17 `W2`).
2.3.1 **A depth band belongs to the pass, not to the node**: `PassDesc::depth_range` in a declaration maps one pass's draws into a segment of the depth buffer;
a node cannot carry it, because two subtrees mapping the same framebuffer would take the unique meaning away from a pixel's depth value (without a per-pixel tag
there is no inverse, and picking has no unique answer). The mapping is order-preserving, but a remapped depth **is no longer a distance**: if the writers of one target use different ranges,
its depth can no longer be read back as a geometric distance.
2.3.2 **Every resolved item has one destination**: a pipeline variant (`topology`) / dynamic state (depth, cull, blend, `polygonMode`, `lineWidth`) / a **data block** (`pointSize` → the draw block's `params.y`, because point size is a vertex-shader output rather than API state). The destination decides "does changing it need a rebuild": none of the three rebuilds (this engine's cull/polygon/line width are all dynamic state), only `topology` enters the variant key — but `pointSize`'s destination is **data**, so it is not even dynamic state. This must be written in `StateResolution.hpp`'s item comment, otherwise the next item is easily slipped into `PipelineKey` by accident.
2.4 **Collection selects only from published values, and there is one rule set**: camera + scene publication (`SceneSnapshot`) + layer mask → a shared immutable command table; the content query and the frame's source both go through `detail::selectSnapshot`, there is no second direct walk. The legacy memo key is **published revision + the view's camera value + layer_mask (+ viewport when needed)**: the camera value is compared WHOLE (`projection`, `view`, `eye`, `target`, `up`), because the collection reads more than a product of two of those fields - a key built from `projection * view` plus the eye once answered one view's billboard for another whose product agreed while its `view` or `up` differed (`../bugs/graphics-scene-memo-key-missing-view-basis.md`). The published revision advances exactly when the picture, a box or a value changes, so "what invalidates the list" is answered by the publication's own version rather than a second epoch bookkeeping. A query inside an edit batch gives the picture at batch start (the same account as `publish`). Batch selection is keyed by `selection_revision` (structure/fold/box/geometry/alpha-mode changes) instead of the whole publication revision, so a pure material/program value edit rebinds the new content table without re-selecting; the frame seam negotiates `collectDrawBatches` before expansion and keeps legacy commands as the fallback.
2.5 **The view context is explicit**: `View` carries the camera values (`CameraSnapshot`), the device-pixel `viewport` and the `layer_mask`; billboarding takes effect only here.
2.6 **Picking is a mechanism**: a ray + a scene walk; selection content/outline/box selection are not in `graphics`. Domain-agnostic selection mechanics live in `appfw` (`appfw-selection.md`); product selection state stays with the product view. Picking, the scene box and collection read the same live baked rows (visibility, folded opacity, resolved layers and layer unions, world matrices and subtree boxes already folded there), so there is one derived table and one invalidation path for collection, bounds and picking; the row's world box rejects a branch before its geometry stream is touched (the geometry query keeps the tolerance-aware slab test for line draws). No node owns a second subtree-box cache or layer-union cache: `Node::subtreeBounds()` computes the current union on demand, and the scene-owned shared `DerivedStreamCache` (validated exact stream identity; direct `Geometry::localBounds()` / `bvh()` remain per-object) shares bounds and lazy triangle/segment trees across placements, with a conservative placement-metric segment BVH for large line draws while the exact segment test decides the hit and ordinal.
2.7 **Lights are the scene's ambient quantity**: lights hang off `Scene`, not off nodes (one scene, one lighting; every pass gets the same one, so the main/offscreen/shadow passes always agree), positions and directions are world coordinates. Node lights (a light moving with a subtree) and per-draw light selection are trigger-gated (backlog T7 / S7), not today's model.

**The scene has no light-count limit**: `addLight` / `setLighting` take as many as they are given, because capacity is a property of the lighting program, not content semantics — the same Scene is drawn today by the forward and the deferred path, and may later be drawn by host programs with different capacities. The limit is `kMaxLights` (`LightAbi.hpp`); excess lights are not represented when packing and one `ChannelIgnored` warning per episode is reported (`vk.content.lights_ignored` on the shipped backend, see `graphics-shader-params.md` §2.2). What should limit the light count is the light-selection policy (backlog S7), not a `Scene` cap.
2.8 **The root must be a root**: a scene is entered from a parentless node. `setRoot` first detaches a node that is already under another Group (the same rule as `Group::addChild`'s automatic detach from the old parent); if the root is adopted by another tree afterwards, it is no longer this scene's root — collection and the bounding box are empty, and the check runs before the memo query, so a list from before the move is never returned. Two scenes may share the same still-root subtree (each keeps its own scene-level state and memo), the seam is only "is it still a root".

2.9 **Transparent order is an object-level approximation**: within one `drawOrder` opaque goes front→back and transparent back→front; the order key is a **documented total-order value**
(`detail::SortKey`: drawOrder → layer (smallest layer index) → opaque/transparent → quantised camera-space depth → row/primitive index), the representative point is
**the world box centre** (without a box it falls back to the command's own matrix origin), and depth is a quantised **camera-space depth** rather than a Euclidean distance. It guarantees the order of "two objects that look separated", it does not guarantee self-intersection, non-convex shapes or several layers at one centre. Content that needs a stronger order goes through `Node::setDrawOrder` (already supported), split geometry,
or a separate pass with an independently sorted transparent pass (trigger in the backlog). The account and the fix record are in `../bugs/graphics-transparent-sort-uses-origin.md`.

2.10 **Node type dispatch goes through the metatype**: the scene walk decides `Node` derived types with `obj_cast<T>` (`vine/Object.hpp`'s metatype parent chain + `static_cast`),
not `dynamic_cast`. Why: there are several checks per node, and measured `obj_cast` is about 2–2.6× `dynamic_cast` on both hit and miss (Debug / MSVC,
20k nodes); it also unifies the spelling the project already uses (`PassChain`). Boundary: this is a **contract** — `T` must carry a correct `VN_OBJECT_META_DECL/IMPL`,
and the meta parent chain must match C++ inheritance; a wrong chain makes `static_cast` land silently at the wrong address. Types not derived from `Object` (`CameraManipulator` and other non-`Object` types)
keep using `dynamic_cast`. It satisfies `G6` / `G10`, the price is that the metatype chain must be kept correct.

2.11 **Derived state gets its own object**: `Scene` holds only the author tree, lights and queries; the baked rows (`SceneBake`), the per-view memo, the edit batch
depth and the published values live in `detail::ScenePublisher` (`src/viz/graphics/src/ScenePublisher.hpp`), and `Scene`'s `collectDrawItems` /
`publish` / `beginEdit` / `endEdit` / `setContentFrame` / `invalidateContent` and three counters all delegate. Why: with the three in one class,
changing the cache or the publication meant touching the author's class (`G1` / `G5`), and the author API had to carry lifetime rules it did not own; split apart, the dependency is only Scene → publisher
(the publisher reads the author's tree, the reverse does not hold). Boundary: `Scene` is **not** the frame's source (W9a deleted its `DrawListSource` base) —
a frame draws a publication (`SnapshotSource`), `Scene::collectDrawItems` answers "what does the current publication draw for this view" (the same
`selectSnapshot` rule as the frame's source, only read on its own thread); the public API and test semantics are unchanged;
`detail::SceneRows::snapshot` remains the private test door forwarding to the publisher; production builds its publication through `Scene::publish()`, and a frame's `SnapshotSource` reads the published value.

2.12 **Three derivation verbs, one meaning each** (naming, `G12`): the state a draw finally uses is reached
through three named steps, and a helper is spelled by **which inputs it takes**, never by what it returns —
`collect*` folds the tree into one authored value (`collectRenderState(node)` answers the still-optional block,
whose unset items mean "nobody on that path said anything", not "the default"); `resolve*` applies **one context**
to an authored value (`resolveRenderState(authored, pass, data_topology, transparent)` answers the final state *and* the
effective assembly — one implementation of the priority table); `effective*` is the **one-step composition**
a caller usually wants (`effectiveRenderState(node)` equals `applyStateDefaults(collectRenderState(node))`, and
`effectiveProgram` / `effectiveMaterial` are the same shape for a single-valued property, whose search ends at
the first override because a program or a material replaces the shading wholesale rather than one item of it).
The fourth spelling that used to exist here, a one-argument `resolveRenderState(state)`, is now
`applyStateDefaults(state)` (**BC-24**): it fills what nobody stated and takes no context, so under this rule it
was never a `resolve*` — and a reader could not tell the two apart without opening the header. It is the state half of
the identity context, `resolveRenderState(state, PassRenderState{}, Topology::Triangles, transparent).state` — no
second default table lives beside the priority table.
Why: while the three words look interchangeable, a reader cannot tell whether a derived value has
already walked the tree, so every call site is read twice (`G1`, `G4`). Boundary: a new derivation picks its verb
by its **inputs** — node and context together is `effective*`, a node alone is `collect*`, a value plus a context
is `resolve*` — and a function that composes two steps says so in its comment.

2.13 **The front face is the AUTHORED face — the placement states it, culling is the view's choice** (`G1` `G4` `G6`
`G10` `G12`): a triangle is front-facing when its vertices are counter-clockwise to the camera in a right-handed world
(`RenderState.hpp`'s `CullMode`), and that definition belongs to the SDK, not to a backend's framebuffer convention —
each backend maps it onto its own front face after its clip fold, and the vk backend's `StateMapping::kFrontFace` is the
constant that agrees with `gl_FrontFacing` and with `CullMode` (pinned in pixels by
`VkContentDrawTest.TheFragmentStageSeesTheSdksFrontFace`, not by an argument about a flipped coordinate system — that
argument had the sign wrong once and every correctly wound surface was a back face to the shading).
The engine's DEFAULT is `CullMode::None`, stated here rather than left implicit in `ResolvedRenderState`: a tessellated
B-rep face or a bounded sheet is a surface on both sides, so no culling is the safe default for content the engine builds
itself. The material carries the statement (`Material::setDoubleSided`, optional: unset / true / false); import sets it on the
material, `DrawItem::applyMaterialSides()` resolves it into the draw's authored cull state (`None` / `Back`) when no
`StateNode` stated a cull mode, and "states nothing" is not "false" — an unstated OBJ keeps the engine default.
THE PLACEMENT IS PART OF THE RULE, because "front" means the front the geometry was AUTHORED with: a reflection (a
negative determinant — a negative scale in a transform, `DrawItem::reversesWinding()`) reverses the winding of every
triangle it places and leaves the authored normal pointing outward, so the draw states the OTHER front face
(`StateMapping::frontFace`; `VK_DYNAMIC_STATE_FRONT_FACE`, one command where the value changes, and none for the usual
unmirrored run). One fact then keeps both readers of the winding on one meaning: `CullMode` culls a mirrored solid's
authored back face instead of its outside, and `gl_FrontFacing` reports the authored front to two-sided shading
(`vnFacingNormal`, one call in both shading stages, which turns a back face's normal toward the viewer because a back face
is the same surface seen from behind). Nothing about a mirror reaches a shader, a varying or an ABI byte — the alternative
(a per-draw flag plus a flat varying, or a determinant per vertex) pays for the same answer at every vertex or every
fragment (`G10`). The one placement this cannot cover is an INSTANCE matrix, recorded in §9.2. A PASS MAY OVERRIDE CULLING AS A
VIEWING SWITCH (`G4` `G14`; ADR-2026-12-21): `PassRenderState::cullMode` (optional, the same override semantics as
`polygonMode`) folds at the override end of the priority table - unset leaves the content's authored cull mode (default
`None`), a set value beats both a `StateNode` and the material's `double_sided` statement for every command the pass draws.
The viewer-side field is `ViewStyle::cull_backfaces`, mapped onto the PICTURE'S GEOMETRY PASSES (`appfw-render-view.md`
§2.5): the picture pass when it draws geometry (the forward picture), otherwise the chain's `PassStage::Geometry` Scene
passes (the deferred G-buffer) - a Fullscreen pass never carries a cull override (`Plan` refuses one, `FieldUnusedByKind`,
because the generated full-screen triangle's winding is a BACK face under the backend's front-face constant, so a cull
override on it would drop the whole picture). A depth / shadow pass, the background and the overlays keep the content's
cull state.

2.14 **A subtree's turn has two OSG spellings, and they are two states** (`G1` `G4` `G6` `G12`): the scene graph is
OSG's, so its class names and their accessors are kept (`Group`, `MatrixTransform`, `PositionAttitudeTransform`,
`AutoTransform`). The quaternion therefore answers twice - `attitude()` / `setAttitude()` on the TRS node,
`rotation()` / `setRotation()` on the billboard - and that is a stated difference rather than an unfinished rename:
an attitude IS the node's whole orientation (the value `Isometry3d::rotation` and `transform()` report), while a
billboard's rotation is applied AFTER the automatic orientation, so the two name one quantity only under
`NoRotation` (§5.3 N6). Boundary: a node that carries an orientation of its own spells it `rotation()` - the
engine's word, and the one `Isometry3d` uses - unless it keeps an OSG class name, in which case it keeps that
class's accessor; whichever it does, the two headers cross-reference each other, because "the counterpart has no
such accessor" was the defect that recorded this (review 18 `Y12`).

2.15 **Publication state is observable by change, not by rescanning** (`G1` `G4` `G10` `G14`): each `ScenePublisher` owns one `SceneChangeFeed`, which holds the root share, one RAII `NodeSubscription` to the root's observer list, a changed-`NodeId` inbox (deduplicated; an allocation failure raises an overflow flag instead of throwing through a `noexcept` mutator, and the publisher answers overflow with one full rebuild), the material/program value clock and the watched position/instance buffers. Node setters mutate first and then announce; the callback only records an id, and `ScenePublisher` maps it to rows and refreshes only the touched rows/ancestors/chunks; a full rebuild re-arms the inbox and value clock because it just read every live value. Edits wholly inside a hidden subtree raise a no-allocation flag instead of an inbox id because no published row can name them, and `invalidateContent()` resets the subtree stamps once and signals one rebuild rather than notifying the root once per node. A scene-level opacity edit is a fold-input change that re-folds the existing table in place, not a table rebuild. Rows hold compact fixed-size values and slot indices, while immutable descriptions and primitive bindings live once per identity in `SceneContent` tables (`GeometrySlot` / `DrawBinding` / `MaterialSlot` / `ProgramSlot`) whose chunk directories and chunks are copy-on-write and shared with previous publications. A new snapshot shares clean 32-row chunks reported by `SceneBake::dirtyChunkFlags()` and shares the immutable `SceneContent` object across row-only publications. A value-only edit replaces one content-table chunk and keeps the row chunks; an alpha-mode change also moves selection because it changes transparent sorting. There is no process-wide observer registry, and a shared root delivers independently to each scene's feed without a destructor invoking an observer.

## 3. Features

### 3.1 Nodes and tree

| # | Feature | Notes |
|---|---|---|
| F1 | `Node` | Name, visibility, opacity, layer, drawOrder, parent chain, world matrix, bounding box. |
| F2 | `Group` | Child container; `addChild` / `removeChild` / `children()`. |
| F3 | Transform nodes | `MatrixTransform`, `PositionAttitudeTransform` (TRS + pivot), `AutoTransform` (billboard). |
| F4 | `StateNode` | Subtree render state (depth / cull / blend / polygon / polygonOffset / pointSize / lineWidth); nestable, deeper overrides. |
| F4a | `DepthRange` | Pass-level depth band: maps one pass's draws into `[min,max]` (default the whole range = no remapping), for semantic layering; order-preserving but no longer a distance. |
| F5 | `Geometry` | Leaf: vertex channels + a `Primitive` list (see `graphics-geometry.md`). |

### 3.2 Folding rules

| # | Fact | Rule |
|---|---|---|
| F6 | Visibility | `isVisible` is a hard gate: an invisible subtree leaves collection, picking and the scene box. |
| F7 | Opacity | The MAGNITUDE: scene × every ancestor × itself. Every setter clamps to [0,1] (`Node::setOpacity` / `Scene::setOpacity`), so the product cannot leave the range or flip sign; a subtree that multiplies to **0** emits no command and answers no ray. Material alpha (its factor and its base map's) is a second magnitude and the material's `alphaMode` says how the product is used, so classification reads both - see `graphics-material.md` §2.7 and `DrawItem::isTransparent`. |
| F8 | Layers | Nearest declaration wins; `clearLayers()` restores inheritance; default `kDefaultLayer`. |
| F9 | drawOrder | Nearest declaration wins; the outer sort key within a pass (higher = drawn later). |
| F10 | material / program | Primitive > geometry-level default > nearest `StateNode` > pass. |
| F11 | State | Every item optional; the priority table (`pass override > content > defaults`) has ONE implementation (`resolveRenderState(authored, pass, data_topology, transparent)`), the ASSEMBLY (topology) is a data fact that travels beside the state in `ResolvedCommandState`, and the transparency class is an input so the blend it resolves is the one the sort's answer implies. A pass states its side in one `PassRenderState`: `depth` is a policy and `polygonMode` / `cullMode` / `pointSize` / `lineWidth` / `topology` are overrides (§2.13). |

### 3.3 Collection

| # | Feature | Notes |
|---|---|---|
| F12 | Command table | `Scene::collectDrawItems(camera, layer_mask, viewport?)` / `(View)`. |
| F13 | Command snapshot | geometry, primitive, model matrix, opacity, draw_order, state, material, program, instance. |
| F14 | memo | Legacy key = published revision + the view's whole camera value (`projection` / `view` / `eye` / `target` / `up`) + layer_mask (+ viewport when needed); a product-only key was the defect in `../bugs/graphics-scene-memo-key-missing-view-basis.md`. Batch selection keys by `selection_revision` and rebinds content on value-only publications. Invalidated automatically when the relevant revision advances. |
| F15 | Frustum culling | The scene's baked rows hold each subtree's box in its own frame and refresh it incrementally from node announcements and watched buffer revisions; moving the camera does not recompute. `Node::subtreeBounds()` is computed on demand for direct callers. |
| F16 | Sorting | `detail::SortKey` total order: drawOrder → layer → opaque/transparent segment → quantised camera depth → row/primitive index; the representative point is the world box centre. Classification is evaluated when a publication is built, so the order is a property of that publication: a material edited through its live object is re-taken into the next one (`refreshValues`), which moves the publication's revision - the memo key - and the table is re-sorted, as `SceneContentCacheTest.AMaterialAlphaModeEditRebatchesAndReorders` requires. `sortCollected` applies its permutation in place (one index array, one move per command, no second command vector). The content query and the frame's source use the same `selectSnapshot`. |
| F17 | Scene box | `Scene::boundingBox(mask)` reads the live baked rows and counts only visible content whose resolved layers hit the mask; a view-dependent placement contributes its conservative row box, an exact `Geometry` uses the row's shared-cache box, and another world-only leaf contributes its own `Node::boundingBox()`. Inside an edit batch it still answers the live content while `publish()` / collection keep the batch-start publication; a `Buffer::edit()` reaches it without a re-announcement call. |

### 3.4 Layers and view context

| # | Feature | Notes |
|---|---|---|
| F18 | L1 content mask | `Node::setLayers` + `PassDesc::layer_mask`; decided on drawable nodes. A SECOND selection sits beside it - which CLASS of surface a pass records (`PassDesc::selection`, `PassSelection`) - and it is a depth pass' statement, not a layer (graphics-rendering.md §2.7). |
| F19 | Row layer fold | Each row's `resolved.layers_union` prunes a subtree whose layers cannot match a mask; collection, picking and the scene box all read it. There is no per-node layer cache or layer epoch. |
| F20 | `View` | Camera values / device-pixel viewport / layer mask; collection and description share the same value. |
| F21 | ViewDependence | `None` / `View` / `ViewAndViewport`; only the last puts the viewport into the memo key. |
| F22 | AutoTransform | `RotateToScreen` / `RotateToCamera` / `RotateToAxis`; `setAutoScaleToScreen` is constant pixels. |
| F23 | Conservative bounds | AutoTransform uses a sphere box centred on position; the scene box does not follow the last camera. |

### 3.5 Picking

| # | Feature | Notes |
|---|---|---|
| F24 | Ray | One answer, one implementation: `CameraSnapshot::screenRay` unprojects both ends of the pixel at the projection's own two clip ends, so an orthographic ray starts on the NEAR plane and reaches what the picture shows (and a perspective one starts at the eye). `Camera::screenToWorldRay` is the live camera's convenience for the same call (`CameraSnapshot::of(*this).screenRay`), so the two cannot give a pixel two different origins. A pointer names a PIXEL, so a pick goes through its centre (`index + 0.5`). The ray is unprojected in VIEW SPACE through `projection` and placed in the world by the affine inverse of `view` - never by inverting `projection * view` as one matrix (N12, §6.3). |
| F25 | Scene query | `RayIntersection::intersectScene` / `intersectSceneAll` for triangles and `intersectSceneLine` for generic line segments, and `Picker::pickRegion` for screen rectangles, all walk the scene's live baked rows (`detail::SceneRows::liveRows`, refreshed from the change feed on demand even inside an edit batch); a row is skipped when its folded opacity is zero, its layer union misses the mask, or its current world box misses the query. The triangle query rejects each draw's placement by its cached local bounds before preparing a lazy draw tree, and the linear path reuses that cached box instead of rescanning positions; the line query rejects row boxes and geometry placements by a tolerance-inflated transformed box before walking segments and queries conformal placements in local space (non-uniform/sheared placements keep the exact world-space walk); a hidden scene (`Scene::isVisible`) and a hidden or fully faded subtree are not picked. |
| F26 | Hit identity | `geometry + primitiveIndex + instanceIndex`; triangle topologies only (list / strip / fan, `isTriangleTopology`). |
| F27 | Mask | The same layer rule as collection; containers are not culled by the mask. |
| F28 | What a pick does NOT read | The pass' viewing switches - clip planes, cull mode, a polygon or topology override - and a billboard's per-view rotation: a selection is a statement about the CONTENT, so it sees the data's topology and a billboard's own placement even when the frame draws it as points or turns it to the camera. Lines are picked only by the separate `LineIntersectionResult` query with a screen-derived tolerance; points are not picked. |

## 4. Public Interface

### 4.1 `Node` / `Group`

| Interface | Purpose |
|---|---|
| `name()` / `setName()` | Debugging and lookup |
| `isVisible()` / `setVisible()` | Subtree hard gate |
| `opacity()` / `setOpacity()` | Subtree multiplication |
| `layers()` / `setLayers()` / `clearLayers()` | L1 content mask |
| `drawOrder()` / `setDrawOrder()` / `clearDrawOrder()` | Order within a pass |
| `parent()` / `worldMatrix()` / `boundingBox()` | Parent-chain queries |
| `contentEpoch()` | The subtree content announcement clock; the invalidation key of `Scene`'s memo, and the invalidation key a host-built subtree cache should use (a contract, not an observation port) |
| `Group::addChild()` / `removeChild()` / `children()` | Structure |

### 4.2 Transforms and state

| Interface | Purpose |
|---|---|
| `MatrixTransform::setMatrix()` / `matrix()` | Local matrix |
| `PositionAttitudeTransform::setPosition()` / `setAttitude()` / `setScale()` / `setPivot()` | TRS |
| `AutoTransform::setAutoRotateMode()` / `setAutoScaleToScreen()` / `setAxis()` / `setNormal()` | billboard |
| `StateNode::setDepth()` / `setCullMode()` / `setBlend()` / `setPolygonMode()` / `setPolygonOffset()` / `setPointSize()` / `setLineWidth()` / `clearRenderState()` / `renderState()` | Subtree state |
| `StateNode::setMaterial()` / `setProgram()` | Subtree material / program |
| `PassDesc::depth_range` / `RenderPass::depthRange()` | The whole pass's depth band (`DepthRange`; unset = the whole range) |
| `resolveRenderState(authored, pass, topology)` | The only resolution point (`StateResolution.hpp`) |
| `PassRenderState::cullMode` | The pass' culling override: unset = the content's authored cull mode (default `None`); set = that `CullMode` for every command the pass draws (the picture pass' backface-culling view switch, §2.13, ADR-2026-12-21) |

### 4.3 Scene and collection

| Interface | Purpose |
|---|---|
| `Scene::setRoot()` / `root()` / `clear()` | Content root (a node that is already elsewhere is detached first); the derived table names its root by identity, so a swapped tree is a new picture, never the old tree's answer (review 22 `Z30`) |
| `Scene::setVisible()` / `setOpacity()` | Scene-level folding; `setVisible(false)` empties the published picture too, and releases nothing (review 22 `Z29`) |
| `Scene::addLight()` / `lights()` / `setLighting()` | Lights |
| `Scene::lightSet()` | One **immutable shared value** of the lights (`LightSet`): cached by every light's `(LightId, revision)` while the list is unchanged, and dropped by every list mutator - a removed light's id is released (see ContentId), so a stale key cannot match a later light; zero copies when describing a pass (B11) |
| `Scene::collectDrawItems()` | Collection |
| `DrawItem::reversesWinding()` | Derived placement fact: the command's model matrix reflects, so what it draws is the authored winding reversed — the backend states the other front face for it (§2.13) |
| `Scene::boundingBox(mask)` | Visible content box |
| `Scene::setContentFrame()` | memo frame token |
| `Scene::findNode(name)` | Lookup by name |

### 4.4 Picking

| Interface | Purpose |
|---|---|
| `Camera::screenToWorldRay()` | Screen → world ray |
| `RayIntersection::intersect()` | One geometry |
| `RayIntersection::intersectScene()` / `intersectSceneAll()` | Scene triangle query |
| `RayIntersection::intersectSceneLine()` | Scene line/segment query with `LinePickTolerance` |
| `RayIntersectionResult` | hit / point / normal / distance / geometry / primitiveIndex / triangleIndex / instanceIndex |
| `LineIntersectionResult` | hit / point / distance / geometry / primitiveIndex / segmentIndex / instanceIndex |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
|---|---|
| C1 | The scene graph is a strict tree; `addChild` detaches from the old parent automatically and refuses cycles. |
| C2 | State folding is nearest declaration wins; containers do no layer-mask pruning. |
| C3 | Collection is a pure function; the memo is driven by the root subtree epoch. |
| C4 | Lights live on the scene: `Scene::lights()` is the only list, there are no node lights and no per-draw light subset; light values are world coordinates. |

### 5.2 Requirements (R#)

| # | Requirement |
|---|---|
| R1 | Selection/highlighting/box selection are business, not the graphics framework; generic selection mechanics live in `appfw` (`appfw-selection.md`). |
| R2 | Picking is a mechanism: a `Camera` ray + `RayIntersection`, no selected state introduced. |
| R3 | A bounding box / world matrix has one answer, on the single parent chain. |

### 5.3 Invariants (N#)

| # | Invariant |
|---|---|
| N1 | A node has one parent; when "one subtree placed several times" is needed, copy the nodes, do not loosen the tree (see D1). |
| N2 | `Node::worldMatrix()` walks the parent chain; inside a traversal accumulate top-down instead of calling it per leaf. |
| N3 | The memo is invalidated by announcement: edits go through a setter or `announceContentChange()`; changing bytes directly only announces a buffer revision, which `SceneChangeFeed` watches for positions/instance streams and which refreshes the live rows used by bounds and picking as well; node observers are root-scoped and receive changed ids only. |
| N4 | Editing one scene must not invalidate another scene's memo (the content epoch is root-subtree level). |
| N5 | The layer decision is on drawable nodes; containers are not culled by the mask, otherwise a descendant's redeclaration would be unreachable. |
| N6 | AutoTransform's auto-rotation is computed in the node's own frame; parent scaling enters the final size. |
| N7 | The triangle query hits triangle primitives only; lines/points are not surfaces there. Line/segment primitives are picked only through the separate generic `LineIntersectionResult` query, which carries its own segment ordinal and tolerance. |
| N8 | `Camera` carries its own aspect; a pass rectangle inconsistent with the camera shape is reported at compile time. |
| N9 | The root must still be a root: `setRoot` detaches a node that is already under another Group; once the root is adopted by `Group::addChild`, that scene's collection and bounding box are empty, and the memo from before the adoption is not reused. |
| N10 | Transparent order is an object-level approximation: the order key takes the quantised camera-space depth of the **world box centre** (without a box it falls back to the matrix origin), and does not handle per-fragment / self-intersection / several layers at one centre; before relying on it confirm the content does not overlap, otherwise use `drawOrder` or split geometry. |
| N11 | Layer folds live in the baked rows (`resolved.layers`, `layers_union`): a layer or structure edit calls `announceContentChange()` and the live rows re-fold that subtree; there is no node-level layer cache or process-wide layer epoch. |
| N12 | A pixel ray is unprojected in view space through `projection` (clip -> view) and mapped to the world by the affine inverse of `view` (direction through its linear part, perspective origin `eye`, orthographic origin the near-plane point); it never inverts `projection * view` or subtracts world points to get a direction (§6.3). |

## 6. Caveats and Traps

### 6.1 One fact, one home

- How it fails: the same state is kept in two places, change one and the other goes stale.
- How to detect it: two writable values / two writable registries appear.
- How to prevent it: go back to §5's N#; keep one owner, everything else read-only.

### 6.2 Backend/platform boundary

- How it fails: platform differences are written into the engine/application layer, and every platform change forks everywhere.
- How to detect it: an "if Windows/X11 then …" branch appears.
- How to prevent it: platform facts stay in the backend, the engine consumes only compiled frame values.

### 6.3 A pixel ray is unprojected in two spaces

- How it fails: inverting `projection * view` as one 4x4 puts the camera's world translation in the projective matrix's last column; with a CAD model far from the origin (`brepstudio` crash: camera at ~1e18) that column quantizes the projection's depth term away in the product and makes the matrix library's Hadamard test refuse it, so `screenRay` answers nullopt and `Camera::screenToWorldRay` throws `bad_optional_access` out of a scroll handler.
- How to detect it: any code that composes `projection * view` (a projection with an affine world transform) before inverting, or subtracts two ~1e18 world points to obtain a direction.
- How to prevent it: unproject the pixel through `projection` alone in view space, choose the near/far ends and direction there, then map the direction and origin with the affine inverse of `view`; never invert the product and never derive a direction from world points.

## 7. Rejected Options

| # | Rejected | Reason |
|---|---|---|
| D1 | Multi-parent / DAG scene graph | `worldMatrix()` / `boundingBox()` / picking identity lose their unique answer; duplicating a subtree means copying nodes. See [ADR](../decisions/ADR-2026-10-23-no-multi-parent-dag.md). |
| D2 | Selection state (selection set / outline / box selection / multi-select) in `graphics` | Picking is a mechanism, selection content is business; shared domain-agnostic mechanics live in `appfw` (`appfw-selection.md`) and never in the renderer. |
| D3 | Built-in LOD / spatial partitioning in the framework | Wait for a real load where "collection itself per frame" is the bottleneck; see the backlog. |
| D4 | Layer-mask pruning on containers | Nearest declaration wins would make a descendant's redeclaration unreachable. |
| D5 | State folding as a per-leaf upward query | O(depth) and allocating; top-down `InheritedState` is the only implementation. |
| D6 | Renaming one transform's accessor so both classes say `rotation()` | It breaks a shipped SDK spelling to remove a difference the two contracts genuinely have; what the rename would fix is the CLASS name (`PositionAttitudeTransform`), and that moves both names together (§2.14). |

## 8. Tests and Acceptance

| # | Criterion |
|---|---|
| T1 | `SceneTest` / `NodeTest` / `GroupTest` / `StateNodeTest` / `RayIntersectionTest`; scene-box layer, structure and row-path cases (`SceneTest.TheSceneBoxFollowsTheLayerMask`, `SceneTest.TheSceneBoxFollowsLayerDeclarationAndStructureChanges`, `SceneTest.TheSceneBoxIsUnaffectedByNonLayerEditsButTracksVisibility`, `SceneTest.TheSceneBoxUsesTheConservativeBoxOfAViewDependentPlacement`, `SceneTest.TheSceneBoxUsesAWorldOnlyLeafsOwnBox`, `SceneTest.TheSceneBoxReadsLiveRowsInsideAnEditBatch`, `SceneTest.APositionBufferEditMovesTheSceneBoxWithoutAnEditCall`); line query cases in `PickerTest.ALinePick*`, including conformal, non-uniform and singular placements (`ALinePickHonorsConformalAndNonUniformPlacements`), the triangle bounds precheck before lazy tree preparation (`PickerTest.APickBoundsRejectsALargeDrawBeforeBuildingItsTree`), hierarchical subtree pruning for triangle and line queries (`PickerTest.APickPrunesASubtreeWhoseCachedBoxMissesTheRay`, `PickerTest.ALinePickPrunesASubtreeWhoseCachedBoxMissesTheTolerance`), and top-down nested transforms (`PickerTest.APickAccumulatesNestedTransforms`). |
| T2 | `SceneContentCacheTest`: editing one scene does not lose another scene's memo. |
| T3 | `ContentLayersTest.VisibilityAndLayersAreTwoQuestions` / `APassThatSelectsNoLayerDrawsNothingAndSaysSoOnce` / `AutoTransformTest` / `PositionAttitudeTransformTest`. |
| T4 | Moving a subtree into the frustum is not hidden by a stale box; a layer conflict is reported once. |
| T5 | `SceneTest.SettingAParentedNodeAsRootDetachesIt` / `SceneTest.ARootAttachedElsewhereTakesTheSceneOutOfThePicture`. |
| T6 | Transparent order: two transparent objects whose local coordinates are far from the origin have a command order consistent with their bounding boxes' distance (the current gap is `../bugs/graphics-transparent-sort-uses-origin.md`). |
| T7 | Face orientation under a placement: a mirrored draw is the AUTHORED front to both readers — `VkContentDrawTest.TheFragmentStageSeesTheSdksFrontFace` (front, authored back, both cull directions, each with and without a mirror) and `VkContentDrawTest.AMirroredPlacementIsLitAsItsUnmirroredTwin` (a lit mirror image, against an unlit control). The derivation is device-free: `DrawItemTest.AMirroredPlacementReversesTheAuthoredWinding`, `VkStateMappingTest.TheFrontFaceStatesTheSdksCounterClockwiseRule`. |
| T8 | The pass culling override folds at the override end of the priority table (beats content and the default; unset leaves the content's word) | `PassStateTest.ThePassCullOverrideBeatsContentAndTheDefaultAndUnsetLeavesContent`, `PassChainTest.AModeAndTheRowsBesideItAreOneStatement`, `VkContentDrawTest.ABackfaceCullingPassOverrideBeatsTheContentAuthoredCullMode` |
| T9 | A pixel ray keeps its direction at machine precision when the camera sits far from the world origin: a perspective camera at ~1e18 answers the same directions as its origin twin, and the wheel over it zooms without throwing | `CameraSnapshotTest.AFarFromOriginPerspectiveStillAnswersItsRay`, `CameraManipulatorTest.TheWheelStillZoomsWhenTheContentSitsFarFromTheOrigin` |

## 9. Status and Evolution

### 9.1 Current status

Current design; the feature points and interfaces are the tables above.

### 9.2 Known gaps / backlog

See `../backlog/graphics.md`; open items stay by trigger condition.

Known limit, stated rather than tracked: a MIRRORED INSTANCE is outside §2.13's fix — one draw states one front face,
while an instance matrix is read per instance in the vertex stage, so a mirrored instance inside an unmirrored draw would
still be culled and shaded as the reverse of what it is (trigger: the first host that places mirrored instances through
one draw; the fix is a split per handedness, which the collection can do inside the existing mechanism). A mirrored NODE
is served (§2.13). The orthographic pick origin (`W1`), opacity-only blending (`W2`) and the double-sided import (`W3`)
are landed here rather than tracked. The backface-culling pass override of §2.13 landed with backlog `T119`
(ADR-2026-12-21): a Fullscreen pass refuses a cull override (`Plan`, `FieldUnusedByKind`), so the cull switch lands on
the picture's geometry passes.

### 9.3 Compatibility / migration

Old names/paths appear only in §7's rejected options or in git history; new code follows §4's interfaces.
`vnFacingNormal` keeps its name and its rule; what moved is the fact underneath it — the front face now follows the
DRAW's placement, so a mirrored node reaches the shading as its authored front (§2.13), and `DrawItem::reversesWinding()`
is the new derived fact a backend reads.

## 10. References

`graphics-architecture.md` · `graphics-geometry.md` · `graphics-rendering.md` · `../backlog/graphics.md`
