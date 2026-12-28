# Review 65 — BrepStudio display reconciliation, lazy range tables and cache seeding

Dated: 2026-12-28. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/brep-display.md`, `.ai/design/brepstudio.md`, `.ai/design/brep-source.md` and
`.ai/design/graphics-content-lifecycle.md`.

Status (2026-12-28): all three findings are fixed in this batch. No graphics SDK, framework plugin ABI or existing
public type layout changed; `brep::TessellationCache::retain()` is an additive SDK method.

Scope: the application-thread path from an opened B-rep document through its first and later edits:
`BrepDocument`'s projection cache, `BrepRenderView::onContentChanged()` -> `BrepScene::build()` ->
`BrepDisplayMap::build()`, and the `brep::TessellationCache` that connects a file read to the document. The target
workload is a large STEP-style assembly where one face edit should stay proportional to the changed body rather than
to the whole assembly, and where unchanged derived caches (local bounds, lazy pick trees, range tables) should
survive the revision.

## 1. Method

1. Traced the open path (`readBrepFile()` -> payload -> `openBrepDocument()` -> `BrepDocument`) and the first edit
   path (`editRequest()` -> `tessellateToAssembly(..., cache)` -> `commitEdit()`), checking which bodies actually
   reuse cached per-body projections.
2. Traced every content-change signal into `BrepRenderView::onContentChanged()` and read `BrepScene::build()` and
   `BrepDisplayMap::build()` for work proportional to all placements or all faces/edges, not to the edited body.
3. Checked which node/leaf identities are stable across an immutable revision: model node structure and occurrence
   paths, source `(mesh, material)` entry identity, and shared geometry buffers.
4. Checked the display-map lookup split: placement/owner indexing versus element range materialization, and which
   queries need range tables at all.
5. Added witnesses for cache seeding, placement reuse with retained derived caches, and lazy range-table creation;
   rebuilt the plugin and ran the affected suites plus static/doc gates.

## 2. What holds (kept)

- **The source/projection revision model is unchanged**: `BrepDocument` still owns one immutable `Assembly` +
  paired `TessellatedAssembly` per revision and validates every install; the cache is still derived state and never
  mutates source bodies.
- **Display identities and addresses are unchanged**: hits still resolve through `BrepDisplayMap` to occurrence path
  + part/body + kind + stable `ElementId`; shared part definitions still place the same chunk buffers in multiple
  `Geometry` leaves; no B-rep vocabulary entered `models` or `graphics`.
- **Picking, selection and highlight contracts are unchanged**: a partially selected placement still gets at most one
  overlay; a fully selected placement still switches material; hidden placements stay unpickable; `BrepScene` still
  keeps the split face/edge roots and reapplies the view display mode after reconciliation.
- **Generic `SceneBuild` stays the one model-to-scene policy**: changed entries in a reconciled scene still go through
  `sceneFromModel()` (one entry conversion, cloned placements, shared source material mapping); there is no second
  converter in the product.

## 3. Findings fixed

### 3.1 F1 (P1, performance/correctness of the edit budget) — a document's first edit re-tessellated the whole assembly *(fixed)*

**Evidence.** `brepstudio::kit::readBrepFile()` called `tessellateToAssembly(*assembly, options, nullptr, ...)` and
`BrepDocument` constructed an empty `TessellationCache`. The payload only carried source, display and options, so on
the first edit `deleteFacesInAssembly()`/`offsetFaceInAssembly()` looked up every body in an empty cache and
re-tessellated every unchanged body of the assembly. Reload had the same hole: `adoptSource()` installed a fresh
projection without seeding the cache. The documented per-body edit budget was therefore only true from the second
edit onward, and `BrepScene` saw new mesh objects for every body on the first edit.

**Why.** `G1`/`G10`: a derived cache that cannot adopt the projection a document already owns is not the owner of
that projection's reuse; the projection boundary and the cache boundary disagreed about the first edit.

**Fix.** Added additive `brep::TessellationCache::retain(assembly, display, options)`: for each `AssemblyBodyRecord`
it finds the immutable source body, verifies the topology-map counts and that every span names one of that body's
entries, copies the record's chunk entries and rebases the face/edge span indices to body-local slots, then stores
the entry under the body and options. `BrepDocument` calls it on construction of a valid pair and in
`adoptSource()` after installing a reload, so the first edit after open/reload already hits every unchanged body
that fits the cache. Malformed records are skipped and a zero-capacity cache stores nothing.

**Test.** `BrepStudioKitTest.RetainSeedsACacheFromAnAlreadyBuiltProjection` builds a two-body projection without a
cache, retains it, reprojects with the cache and asserts both bodies are cache hits with shared mesh pointers (and
zero capacity stores nothing). `BrepStudioTest.SceneReusesUnchangedPlacementsAcrossARevisionAndDisplayMapBuildsRangesLazily`
also depends on the seeded cache: editing part 1 leaves part 2's geometry leaf pointer unchanged.

### 3.2 F2 (P2, performance/derived-cache loss) — every document change discarded the whole scene graph *(fixed)*

**Evidence.** `BrepRenderView::onContentChanged()` cleared the view roots and `scene_`, and `buildScene()` cleared the
scene again before `BrepScene::build()`. `BrepScene::build()` then called `sceneFromModel()` for both face and edge
partitions, recreating every node group and every `Geometry` leaf (re-validating each chunk mesh's indices with
`TriangleMesh::isValid()`/`LineMesh::isValid()`) and losing every placement's cached local bounds and lazy triangle
BVH. Editing one body of a multi-part assembly paid that cost for all unchanged parts, and picking any unchanged
part afterwards rebuilt its pick tree.

**Why.** `G10`/`G11`: an immutable revision shares unchanged body meshes with the previous revision; the view's
derived scene should be reconciled against that stable identity, not rebuilt from zero because the top-level
snapshot handle changed.

**Fix.** `BrepScene::build()` now retains the previous node structure and per-node placement leaves. When the model's
node hierarchy, names/transforms and topology node paths/parts still match and the kind presence is unchanged:
- each old `NodeLeaf` is matched by its source `(mesh, material)` identity within `(node, kind)`, so an unchanged
  body chunk keeps the exact `Geometry` object and its derived caches/material binding;
- missing leaves are grouped by new model entry and converted once through a synthetic `sceneFromModel()` call,
  which reuses the generic material/geometry policy and clones buffers for all placements of the changed entry;
- type-only changes are matched with the source mesh identity, so shifted entry indices after a chunk-count change do
  not force a rebuild of unchanged chunks;
- only node groups whose leaf/child list actually changed are relinked; unchanged groups keep their children in
  place;
- any structural mismatch (reload with a different tree, transform/name change, presence change, invalid entry or
  unexpected conversion skip) returns to one full `sceneFromModel()` build.

`BrepRenderView::onContentChanged()` no longer detaches roots or clears `scene_` before `buildScene()`, and
`buildScene()` no longer clears the scene before `BrepScene::build()`; the empty-document branch clears explicitly.

**Test.** `BrepStudioTest.SceneReusesUnchangedPlacementsAcrossARevisionAndDisplayMapBuildsRangesLazily` opens a
two-part assembly, computes part 2's local bounds and lazy BVH, edits part 1, and asserts part 2's face and edge
placement pointers, node index, bounds computation count and built BVH are unchanged while the edited part still
resolves fresh face addresses through the revised topology map.

### 3.3 F3 (P2, performance) — the display map rebuilt every body's element rows on every content change *(fixed)*

**Evidence.** `BrepDisplayMap::build()` scanned every face and edge record of every body in `AssemblyTopology`,
allocated a `Row` vector, sorted it by `(entry, first_ordinal)` and copied the ranges into per-entry tables before
any query. A single face edit rebuilds the map; all unchanged bodies paid an O(elements log elements) scan and copy
even when no hit, selection or highlight asked for their ranges. The build also re-resolved each body's source part
and body for its owner-context lookup.

**Why.** `G10`/`G11`: the display map is two derived indexes with different use frequencies — placement/owner
addressing is built with the scene, while element ranges are only needed for the bodies actually queried. Eagerly
materializing every body's ranges on every edit made the map cost proportional to the whole assembly, not to the
edited body or selection.

**Fix.** `BrepDisplayMap::build()` now indexes placement rows, placement owners and per-node entry rows only; each
`BodyTable` retains its source topology and topology-map pointers. Per-`(body, kind)` `KindTable`s (entry ranges,
sorted entry refs, element count) are materialized on the first query for that body/kind and shared by all
placements of a shared definition. `resolve()`, `addressAt()`, `placementRanges()`, `displayedElementCount()`,
`visitElementRangePlacements()` and range-backed queries go through `ensureKindTable()`/`findEntryTable()`;
`forEachElementPlacements()` still resolves only the source map. `BrepDisplayMap::numbers()` exposes cumulative
`kind_tables_built` as the deterministic witness.

**Test.** The same GUI case asserts `numbers().kind_tables_built == 0` after open, becomes 1 after querying a face
placement and 2 after an edge placement, stays unchanged across an edit's scene/map rebuild, and becomes 3 when
the new map's unchanged body is queried. Existing display-map sharing/bulk-lookup tests stay green.

## 4. Checked and kept

- **No display-side merge/draw batching** was added; placement identity still drives picking/selection and chunk
  buffers stay shared per source entry.
- **No generic scene API change** was made: `SceneBuild` remains the policy for entry conversion/materials, and the
  product owns only retained placement identity and relinking of its own roots.
- **No background-thread scene building**: the view remains on the application thread as the design requires; the
  reconciliation removes repeated work rather than moving UI-owned scene objects across threads.
- **No selection-state migration into the document**: selection still retargets through the display map and
  `ElementMap`, and hidden/source identities remain view state.

## 5. Deferred and recorded

- **One-time record copy on open/reload**: `TessellationCache::retain()` copies each body's topology records once so
  the document cache starts seeded; this belongs to the same record-copy family as the tessellation cache's per-hit
  copies recorded in `../backlog/brep.md` item 4, whose trigger is the fixed large-assembly benchmark.
- **Default cache capacity (64 body revisions)**: an assembly with more bodies than the LRU holds will still miss
  the oldest unchanged bodies on an edit. The capacity remains the documented conservative bound
  (`brep-source.md` `N16`); the large-assembly benchmark is the trigger to revisit it, not an unmeasured increase.
- **`BrepRenderView::buildScene()` still performs an O(placements) reconciliation pass and rebuilds placement
  rows**, and `BrepStructurePanel` still rebuilds its Qt rows on content change. Those are bounded by the
  occurrence/chunk placement counts (not face/edge counts); no measurement yet calls for a second retained index.

## 6. Verified

- `test_brep`: **46 cases / 4 suites**, 44 passed, 2 environment skips (`Construction.aBuildWithoutABackendProducesNoSolid`,
  `Tessellation.aBuildWithoutABackendProducesNoMesh`).
- `test_brepstudio`: **23 cases / 1 suite**, 23 passed.
- `test_graphics`: **907 cases / 92 suites**, 907 passed.
- `test_gui` targeted B-rep/BrepStudio suites
  (`BrepStudioTest.*:BrepSelectionModelTest.*:BrepDisplayStatusPresenterTest.*:BrepStudioRibbonTest.*:BrepStudioBackstageTest.*`):
  **50 cases / 5 suites**, 50 passed. The full `test_gui` remains blocked by the pre-existing offscreen console-timeout
  tests (`tests/test_gui/test_gui.cpp:13303`, "等待控制台超时").
- `vn_plugin_brepstudio` built clean; serial `cmake --build build --target test_brep test_brepstudio test_graphics test_gui vn_plugin_brepstudio -j2`.
- Static/doc gates green: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`,
  `check_doc_symbols.py`, `check_public_docs.py`, `check_api_style.py`, `check_include_hygiene.py`,
  `check_export_annotations.py`, `check_comment_blocks.py`, `check_header_symbols.py`, `check_backend_abi.py`, and
  `git diff --check`.

## 7. References

- Code: `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `src/base/brep/src/Tessellation.cpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepDocument.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepScene.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepDisplayMap.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepRenderView.hpp`.
- Tests: `tests/test_brepstudio/BrepStudioKitTest.cpp`, `tests/test_gui/BrepStudioTest.cpp`.
- Design: `.ai/design/brep-source.md` 2.5 / 3.7 / 4 / T6; `.ai/design/brep-display.md` 2.5-2.6 / 3.1 F4 / 9.1-9.2;
  `.ai/design/brepstudio.md` 2.2-2.4 / T4; `.ai/backlog/brep.md` items 3-4.
