# Review 67 — BrepStudio display structure and maintainability

Dated: 2026-12-29. Non-authoritative: this page records the structural cleanup and the reasoning behind it; the
normative text is `.ai/design/brep-display.md` and `.ai/design/brepstudio.md`.

Status (2026-12-29): implemented in this batch. No graphics SDK, `brep` SDK or framework plugin ABI changed; no
existing public type layout changed.

Scope: structure, clarity and extensibility of the BrepStudio display path after reviews 65-66 —
`BrepScene`, `BrepDisplayMap`, `BrepRenderView`, `BrepDocument` and `TessellationCache::retain()`.

## 1. Findings

### F1 (P1, structure/extensibility) — `BrepScene` duplicated all state and every branch per element kind

`BrepScene` held parallel `face_nodes_`/`edge_nodes_`, `face_node_leaves_`/`edge_node_leaves_`, `face_root_`/`edge_root_`,
`has_face_entries_`/`has_edge_entries_` and `face_material_`/`edge_material_`, and every reconciliation step
(`planKind`, `convertMissing`, `validatePlan`, `applyPlan`, `adoptPlan`, `collectMaterialBindings`) was called once for
face and once for edge from `reconcile()`/`buildFull()`. The `KindPlan` helpers and the leaf identity hash lived in
`BrepScene` even though they operate on one kind's table. Adding a displayed kind (for example the planned vertex
display path) meant touching every duplicated field/call site, and `buildFull()`/`reconcile()` had separate placement
collection loops that could drift.

**Fix.** Added private-header `BrepScenePartition` (`.hpp` interface, `.cpp` implementation compiled into both the
plugin and `test_gui`) owning one kind's node table, retained leaf rows, final root, entry presence and base material.
Its methods own planning (with a named `NodeLeaf::SourceKey`/`SourceKeyHash`), material-binding collection, synthetic
missing-entry conversion, validation, group relinking, adoption and placement collection. `BrepScene` now has one
`std::array<BrepScenePartition, 2>` (face then edge), derives `splitEdgeScene()` from both roots, returns `mainRoot()`
from the present partition, and loops over partitions for reconcile/build/visibility operations. Full-build placement
collection runs through the same partition placement walk as reconciliation, so there is one placement order.

### F2 (P1, structure/consistency) — `BrepDisplayMap` encoded lazy state and owner context twice

`KindTable` carried a `built` flag beside its vectors (an invalid "built but empty" state was representable),
`OwnerContext` copied `source_topology` and `topology_map` out of `BodyTable`, `bodyTableFor()` recovered a body
index by one pointer subtraction only for `resolveOwnerContext()` to repeat the subtraction against another vector,
and the Face/Edge validity check was repeated in five methods.

**Fix.** A body/kind table is `std::optional<KindTable>` (empty means not materialized), `OwnerContext` holds the
resolved `BodyTable*` plus body index/node/source ids, `resolveOwnerContext()` computes the body index once, and
`isDisplayedElementKind()` is the one Face/Edge predicate used by bulk/lazy lookups and highlight-facing count queries.

### F3 (P2, clarity) — `BrepRenderView` repeated setup/clear/pick branches

The empty-pair and no-roots paths in `buildScene()` duplicated scene clearing/selection clearing, the viewer recipe
was built in two places, edge-scene selection was repeated in visibility and picking, and `handlePick()` contained a
three-way domain dispatch inline with two long hit-conversion branches.

**Fix.** Extracted `applyViewerRecipe()`, `clearSceneContent()`, `installScene()`, `applyHiddenVisibility()`,
`reconcileSelection()`, `displayTopology()`, `edgeDrawScene()`, `placementScene()` and per-domain
`pickBody()`/`pickElement()`/`pickOccurrence()` helpers. `buildScene()` is now a short sequence: capture/validate
document pair, build/reconcile scene, install scene, reapply hidden occurrences, reconcile selection.

### F4 (P2, clarity) — `BrepDocument` duplicated snapshot restoration and empty-source refusals

`undo()` and `redo()` repeated the move/install/revision/baseline announcement sequence, and `deleteFaces()` /
`offsetFace()` repeated the no-source refusal construction.

**Fix.** Added `restoreSnapshot()` and `noSourceRefusal()`. `adoptSource()` moves its snapshot handles into
`installSnapshot()` after validation.

### F5 (P2, clarity) — `TessellationCache::retain()` mixed record validation with the retention loop

The 100-line `retain()` body carried local `find_body`, `spans_fit`, rebase and conversion logic, making the
capacity-bounded reverse walk hard to read.

**Fix.** Factored `findSourceBody()`, `elementSpansFit()` and `retainedBodyData()` in an anonymous namespace in
`Tessellation.cpp`; `retain()` is now the bounded reverse walk and store loop.

### F6 (P2, correctness/cost) — incremental conversion converted retained materials only to throw them away

`BrepScenePartition::convertMissing()` builds a synthetic model from the missing entries; if an entry's source
material already has a retained converted binding, `sceneFromModel()` still produced a throwaway `graphics::Material`
for that source material before the retained binding overwrote the leaf's material. The fix clears the synthetic
entry's material when the binding map already holds that source material (the binding is applied after conversion),
while leaving a new source material on the entry so the synthetic build converts it normally. The old behavior was
not observable in the shared-material witness, so added
`BrepStudioTest.SceneReconcileConvertsANewSourceMaterialForChangedEntries` to pin both the new-material conversion and
the unchanged sibling part.

## 2. Header/cpp decision

`BrepScenePartition` is declared in `BrepScenePartition.hpp` and implemented in `BrepScenePartition.cpp`. The
partition implementation is new, self-contained and roughly half the display-reconciliation code; keeping it in a
single translation unit keeps the class interface readable and avoids inlining the conversion/relink algorithms into
every consumer of `BrepScene.hpp`. The plugin's `_vn_module_sources()` glob picks the new `.cpp` up automatically;
`tests/test_gui/CMakeLists.txt` lists it explicitly beside the other BrepStudio plugin sources it compiles.

The existing BrepStudio core headers (`BrepScene.hpp`, `BrepDisplayMap.hpp`, `BrepSelection.hpp`, `BrepHighlight.hpp`,
`BrepRenderView.hpp`, `BrepDocument.hpp`) remain header-only inline, matching the plugin's existing pattern and the
MeshStudio core headers; moving them to `.cpp` would be a larger cross-target build change with no current
requirement. Their public/private interfaces are unchanged.

## 3. Verified

- `test_brepstudio`: 24/24 passed.
- `test_brep`: 46 cases / 4 suites, 44 passed, 2 environment skips
  (`Construction.aBuildWithoutABackendProducesNoSolid`, `Tessellation.aBuildWithoutABackendProducesNoMesh`).
- `test_gui` targeted B-rep/BrepStudio suites
  (`BrepStudioTest.*:BrepSelectionModelTest.*:BrepDisplayStatusPresenterTest.*:BrepStudioRibbonTest.*:BrepStudioBackstageTest.*`):
  53/53 passed (includes the new material witness).
- `test_graphics`: 907/907 passed.
- `vn_plugin_brepstudio` built cleanly; static/doc gates green.

## 4. References

- Code: `src/apps/brepstudio/plugins/brepstudio/src/BrepScenePartition.hpp/.cpp`, `BrepScene.hpp`,
  `BrepDisplayMap.hpp`, `BrepRenderView.hpp`, `BrepDocument.hpp`, `src/base/brep/src/Tessellation.cpp`.
- Tests: `tests/test_gui/BrepStudioTest.cpp`, `tests/test_gui/CMakeLists.txt`.
- Design: `.ai/design/brep-display.md` 2.5 / 2.6 / T4; `.ai/design/brepstudio.md` 2.4 / T4.
