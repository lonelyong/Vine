# Review 66 — BrepStudio reconciliation hardening

Dated: 2026-12-28. Non-authoritative: this page records the follow-up review and fix shapes; the normative text is
`.ai/design/brep-display.md`, `.ai/design/brepstudio.md`, `.ai/design/brep-source.md`.

Status (2026-12-28): all findings are fixed in this batch. No graphics SDK, framework plugin ABI or existing public
type layout changed; the only public surface addition remains the additive `brep::TessellationCache::retain()` from
review 65.

Scope: correctness, maintainability and cost of the review-65 code paths — `TessellationCache::retain()`,
`BrepDocument` cache seeding and placed-count recount, `BrepScene` incremental reconciliation, `BrepDisplayMap` lazy
range tables, and `BrepRenderView`'s content-change flow.

## 1. Method

1. Re-read every branch of `BrepScene::reconcile()` against the projection shapes the rest of the product already
   supports (simultaneous faces+edges, face-only, edge-only, shared definitions, missing/converted entries, repeated
   placements).
2. Checked the algorithmic cost of reuse planning for a multi-chunk node and the number of allocations/copies in
   `retain()` and material-binding collection.
3. Checked identity invariants across a revision: converted `graphics::Material` identity per source material and
   scene partition, retained leaf identity, display-map range-table laziness.
4. Checked `BrepDocument::recount()` as part of the edit/undo/reload application-thread path.
5. Added witnesses for one-kind reconciliation, material identity, malformed `retain()` records/options/capacity and
   undo retention, then reran the affected suites and static/doc gates.

## 2. Findings fixed

### 2.1 F1 (P1, correctness/performance) — face-only and edge-only projections never reconciled *(fixed)*

**Evidence.** `BrepScene::validatePlan()` rejected any node whose kind scene node was null when the model node had
children (`if (scene_node == nullptr) { if (!leaves.empty() || !node.children.empty()) return false; }`). In a
face-only projection the edge partition has no scene nodes at all (`edge_nodes_` is all null), and the root assembly
node has children — so validation failed and every edit of a face-only or edge-only projection fell back to a full
scene rebuild. The common two-kind projection used by the GUI fixture never exercised the branch.

**Why.** `G1`/`G10`: an absent element partition is a legitimate empty tree, not a corrupt partial tree; conflating the
two made the retained-scene budget depend on which tessellation options happened to be enabled.

**Fix.** `validatePlan()` accepts a null scene node when its planned leaf row is empty and does not inspect children of
an absent node; a partial tree with a present parent and a missing child is still rejected by the parent's child
check. Planning already produces empty rows for an absent kind, and apply/adopt skip the absent table.

**Test.** `BrepStudioTest.SceneReusesUnchangedPlacementsWhenTheProjectionHasOneKind` opens a two-part assembly with
faces-only and edges-only projections, edits part 1, and asserts part 2's placement leaf pointer is unchanged; the
test fixture now carries each scene's exact `TessellationOptions` in its payload instead of reusing the default
two-kind options.

### 2.2 F2 (P1, performance) — changed-node reuse was quadratic and scanned materials eagerly *(fixed)*

**Evidence.** The review-65 slow path searched the whole old leaf row for every new entry of a changed node, so a
part node with many chunk entries paid O(old x new) pointer comparisons when one body changed. It also collected
material bindings by walking every placement on every edit even though B-rep projections carry no source materials,
and missing entries were converted through a synthetic model with one child node per placement.

**Why.** `G10`/`G7`: the reconciliation is meant to keep edit cost tied to changed chunks; an inner linear search
put the chunk count back into a quadratic term, and unnecessary per-edit scans/allocations moved cost into the
unchanged path.

**Fix.**
- `planKind()` indexes a changed node's old row once by source `(mesh, material)` identity with linked chains of old
  indices, preserving reuse order for repeated placements and making planning O(old + new).
- `BrepScene` tracks whether retained leaves carry any source material; binding maps are built only when a changed
  entry actually has one.
- `convertMissing()` builds a single synthetic root node whose `meshes` list names the missing entries in placement
  order; `sceneFromModel()` still does one conversion per entry and clones per placement.

**Test.** Covered by the existing scene-reuse, one-kind and material-identity GUI witnesses; no timing threshold is
asserted (the fixed benchmark remains backlog).

### 2.3 F3 (P1, correctness/extensibility) — incremental conversion split converted material identity *(fixed)*

**Evidence.** A missing entry is converted through a synthetic `sceneFromModel()` call, whose material cache is
per-call. With a source material shared by unchanged and changed entries, the changed entry received a second
`graphics::Material` object for the same source material and partition, violating `SceneBuild`'s one-source-material
to one-converted-material identity and splitting backend batch keys.

**Why.** `G1`/`G10`: material identity is a fact of the conversion boundary; retaining geometry but not the
converted material binding makes the revision depend on which entries changed.

**Fix.** `collectMaterialBindings()` records each retained leaf's converted binding per partition keyed by source
material; `convertMissing()` applies it to newly converted leaves of the same source material, and still applies the
shared face/edge default material when the source material is null. The view clears highlight overrides before
rebuilding (`BrepRenderView::buildScene()` starts with `BrepHighlight::clearScene()`), so the recorded binding is the
conversion's base binding.

**Test.** `BrepStudioTest.SceneReconcileKeepsConvertedMaterialIdentityPerPartition` attaches one
`models::ColorMaterial` to all entries of a two-part projection, verifies one converted face material and one edge
material in the full build, then replaces part 1's chunk meshes with cloned pointers and asserts unchanged part 2
leaves and materials stay identical while part 1's new face/edge leaves reuse their partition's converted material.

### 2.4 F4 (P2, correctness/cost) — `TessellationCache::retain()` accepted inconsistent records and over-copied *(fixed)*

**Evidence.** Retain checked source body existence, topology-map counts and that each span named one of the record's
own entries, but not that requested `TessellationOptions` covered the entry mesh kinds, that entry meshes were
non-null, or that spans fit their mesh triangle/segment counts. It found a source body with a linear scan of the
part's bodies, copied `Pending::data` a second time inside `store()`, and copied every body even when a small LRU
would immediately evict all but the newest `capacity()` records.

**Why.** `G4`/`G10`: a cache seeding boundary must reject malformed or option-mismatched records before they can
poison later projections, and copying records that cannot survive capacity is wasted open/reload work.

**Fix.**
- Retain validates entry mesh kinds against `options.faces`/`options.edges`, non-null entry meshes, and span count
  and range fit against local mesh triangle/segment counts; `find_body` uses binary search over `Part::bodies()`.
- `TessellationCacheAccess::store()` takes `BodyTessellation` by value, so projection callers copy once while
  `retain()` moves its validated data into the cache with no second copy.
- Retain walks body records from the end, keeping only the newest valid records up to `capacity()` (equivalent to
  storing the whole valid sequence and letting the LRU evict the front), then stores them in forward order.
- **Test.** `BrepStudioKitTest.RetainRejectsInconsistentRecordsMismatchedOptionsAndOverflow` covers a count-mismatched
  map, a foreign-entry span, mismatched option kinds and bounded capacity; the original seed test now also asserts
  `projected->matches(*assembly)`.

### 2.5 F5 (P2, performance) — placed-count recount rescanned every occurrence *(fixed)*

**Evidence.** `BrepDocument::recount()` ran after every construction, edit, undo/redo and reload and, for each model
node occurrence, walked the source part's body list and the node's mesh-entry list. A shared part placed across many
occurrences paid O(occurrences x (bodies + chunk entries)) on every content change even though only one body changed.

**Why.** `G10`: placed counts are document facts derived from topology plus occurrence count; repeated work over
occurrences is not proportional to the change.

**Fix.** `recount()` aggregates body, face, edge and triangle totals once per `PartId` from
`AssemblyTopology::bodies()` and the paired model entries, then adds a part's totals for every node record naming it.
Placed totals stay identical (existing info-panel counts, edit/undo tests and all BrepStudio GUI cases pass).

## 3. Clarity and maintainability changes

- `BrepDisplayMap` now has one `entryTableForPlacement()` validation path shared by `resolve()`, `addressAt()` and
  `placementRanges()`; `deriveKindTable()` isolates the lazy range-table derivation from the one-time materialize
  check; the dead `OwnerContext::body_table` field is removed; `placement_bodies_` is renamed
  `placement_body_indices_`; and `Numbers::kind_tables_built` names the per-body/kind counter accurately. The class
  docs state that lazy materialization mutates derived state from const queries and that the map is application-thread
  state.
- `BrepScene` reconciliation is split into named helpers (`entryKind`, `collectMaterialBindings`, `planKind`,
  `convertMissing`, `validatePlan`, `applyPlan`, `adoptPlan`, `collectPlacements`) with a `KindPlan` plan type;
  planning no longer moves rows out of the retained tables before validation succeeds, so a false return really leaves
  the retained scene untouched. The previous node `NodeLeaf` rows are moved into place only in `adoptPlan()` after
  validation and conversion.
- `BrepRenderView::onContentChanged()` no longer calls `BrepHighlight::clearScene()` twice per content change (the
  view-null branch clears it directly; `buildScene()` keeps its own clear for initial activation and rebuilds).
- `BrepDocument` docs state cache seeding at construction/reload adoption; `TessellationCache::retain()` docs state
  the full validation, capacity bound and zero-capacity behavior.

## 4. Checked and kept

- **No graphics SDK or framework ABI change**: `SceneBuild` and `Geometry` stay generic; `BrepScene` only calls
  `sceneFromModel()` and reuses `Geometry` handles.
- **No selection/address vocabulary movement**: display addresses remain occurrence path + part/body/kind + stable
  element id; no B-rep vocabulary enters `models` or `graphics`.
- **No caching of body topology validation in the document**: `TessellatedAssembly::matches()` remains the single
  pair validation at install boundaries; `retain()`'s per-body checks are cache-seeding defense, not a second pair
  validator.
- **Lazy display-map tables stay lazy**: opening/editing does not materialize body/kind range tables; only the first
  query for a body/kind does. The GUI witness still asserts zero built after open and no new tables on rebuild.

## 5. Deferred and recorded

- **One-time retain copy and per-hit cache record copies**: still structural while `TopologyMap` spans hold absolute
  projection entry indices; recorded in `../backlog/brep.md` item 4, trigger is the fixed large-assembly benchmark.
- **Default 64-body LRU capacity**: retain now skips records that cannot survive capacity, but an assembly with more
  bodies than 64 still misses the oldest bodies on an edit; benchmark-triggered capacity tuning stays in
  `../backlog/brep.md` item 3-4.
- **`BrepScene::reconcile()` remains O(nodes + placements)** for structure comparison, validation, relinking checks
  and placement-row collection; it is bounded by occurrences/chunk placements rather than face/edge counts and is
  covered by the recorded large-assembly benchmark trigger.
- **`BrepRenderView::buildScene()` still runs selection retarget/prune/highlight and recipe setup per content change**
  (selection-proportional, not whole-assembly-proportional); no measurement yet calls for a retained view-state path.

## 6. Verified

- `test_brep`: **46 cases / 4 suites**, 44 passed, 2 environment skips (`Construction.aBuildWithoutABackendProducesNoSolid`,
  `Tessellation.aBuildWithoutABackendProducesNoMesh`).
- `test_brepstudio`: **24 cases / 1 suite**, 24 passed.
- `test_graphics`: **907 cases / 92 suites**, 907 passed.
- `test_gui` targeted B-rep/BrepStudio suites
  (`BrepStudioTest.*:BrepSelectionModelTest.*:BrepDisplayStatusPresenterTest.*:BrepStudioRibbonTest.*:BrepStudioBackstageTest.*`):
  **52 cases / 5 suites**, 52 passed. Full `test_gui` remains blocked by the pre-existing offscreen console-timeout
  tests.
- `vn_plugin_brepstudio` built cleanly with serial `-j2`; static/doc gates green: `check_ai_docs.py --strict`,
  `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`, `check_public_docs.py`, `check_api_style.py`,
  `check_include_hygiene.py`, `check_export_annotations.py`, `check_comment_blocks.py`, `check_header_symbols.py`,
  backend/VK checks and `git diff --check`.

## 7. References

- Code: `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `src/base/brep/src/Tessellation.cpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepDocument.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepScene.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepDisplayMap.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepRenderView.hpp`.
- Tests: `tests/test_brepstudio/BrepStudioKitTest.cpp`, `tests/test_gui/BrepStudioTest.cpp`.
- Design: `.ai/design/brep-source.md` 2.5 / 3.7 / T6; `.ai/design/brep-display.md` 2.5 / T4;
  `.ai/design/brepstudio.md` 2.2 / T4; `.ai/backlog/brep.md` items 3-4.
