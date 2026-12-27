# Selection mechanics: one framework vocabulary, product-owned selection

> **Status**: current (domain-agnostic selection mechanics in `appfw/Selection.hpp`; BrepStudio and MeshStudio
> migrated to the shared modes, domain layout/state machine, deterministic sets and change delta; RobotStudio's
> single-object selection remains its own view state until multi-selection `RS2`)
> **Last verified**: 2026-12-27
> **Scope**: the domain-agnostic selection vocabulary and mechanics in `vn::appfw`: `SelectionMode` and modifier
> mapping, selection domains and retention groups, the active-domain state machine, deterministic sparse/dense
> selection sets, the generic change delta, and how product views map it to typed APIs and signals. It excludes
> ray/scene picking (`graphics-interaction.md` 2.5), highlight visuals (`brepstudio.md` 2.4,
> `meshstudio-editing.md` 2.3), product selection identities and domains (`brep-source.md` 2.4, `brepstudio.md` 2.4,
> `meshstudio-editing.md` 2.1), documents/undo, and commands.
> **Sources**: `src/fw/appfw/sdk/vine/appfw/Selection.hpp`,
> `src/apps/brepstudio/plugins/brepstudio/src/BrepElements.hpp`,
> `src/apps/brepstudio/plugins/brepstudio/src/BrepRenderView.hpp`,
> `src/apps/brepstudio/plugins/brepstudio/src/BrepStructurePanel.hpp`,
> `src/apps/meshstudio/plugins/meshstudio/src/ModelSelection.hpp`,
> `src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp`,
> `src/apps/meshstudio/plugins/meshstudio/src/ModelStructurePanel.hpp`,
> `tests/test_appfw/SelectionTest.cpp`, `tests/test_gui/BrepSelectionModelTest.cpp`,
> `tests/test_gui/ModelSelectionTest.cpp`, `tests/test_gui/ModelSceneTest.cpp`,
> `.ai/decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md`,
> `.ai/decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`.
> **Backlog**: `../backlog/graphics.md` `T2` (closed by this page for the shared mechanics; picking stays in
> `graphics`).

## 1. Overview

### 1.1 Problem and background

Two products implemented selection side by side with incompatible vocabularies:

- MeshStudio's `ModelSelection` used a `PickKind { Part, Face, Edge, Triangle }` that mixed the interaction target
  with an element kind, an `additive` boolean instead of an explicit mode, a private `ElementBitset`, and a
  `SelectionChange` with ad-hoc boolean fields. It had no `Remove` mode and could not describe what changed by domain.
- BrepStudio's `BrepSelection` had the better vocabulary (`SelectionDomain`, `SelectionMode`,
  `SelectionChange`), but duplicated the modifier mapping in its view and Qt panel, hand-rolled set storage, and
  still let `selectElement(Remove)` clear another domain and switch the active domain because the operation did not
  distinguish deletion from an address selection.
- Both products copied the same domain-retention rules (`Face`/`Edge` retained, point/placement groups exclusive)
  into hand-written branches that drifted.
- The framework had picking (`graphics::Picker`) but no shared selection mechanics; `graphics-scene.md` 2.6 rejects
  selection state in `graphics` correctly, while the application framework had nowhere for the reusable *mechanics*
  (modes, group rules, sets, change deltas, modifier mapping) to live.

The trigger for such an abstraction is present: two products already rewrite the same selection semantics. The fix
is not to move product state into `graphics`, `models` or the document, and not to invent a type-erased universal
selection object; it is to give `appfw` one domain-agnostic mechanism that products compose with their own typed
identities and views.

### 1.2 Goals

- One framework vocabulary for the four action modes and their modifier mapping: `SelectionMode` and
  `selectionModeFor()`.
- One framework state machine for active domains and retention groups: layout data plus `SelectionDomainState`.
- Deterministic reusable selection containers: sorted-unique sparse `SelectionSet<Key>` and tail-safe dense
  `OrdinalSelectionSet`, both applying the shared mode algebra.
- One generic change value `SelectionChange<Domain, DomainCount>` reporting active-domain and per-domain content
  changes without product-specific boolean fields.
- Typed product APIs remain typed: BrepStudio keeps `ElementAddress`/`PlacedBody`/`OccurrencePath`, MeshStudio keeps
  `TriangleRef` and node index; no framework `std::any` key or universal selection view.
- Selection stays view state: never saved, never dirtying a document, never living on `models::Model`/`BrepShape`/
  `graphics::Geometry`; product views map change values to their existing signals.

### 1.3 Non-goals

- No picking, raycast or box/window query in this layer (`graphics-interaction.md` 2.5; box selection is a picking
  query and remains product/backlog work).
- No highlight rendering, overlay geometry, material switch or scene construction (product-owned; see
  `brepstudio.md` 2.4 and `meshstudio-editing.md` 2.3).
- No product identities, domains, stable-id maps, visibility rules or edit retargeting; those stay in `brep`,
  `brepstudio` and `meshstudio`.
- No document history, undo, persistence or dirty state.
- No global selection service/registry and no type-erased `SelectionView` interface across products.
- No multi-selection for RobotStudio yet (`robotstudio.md` 2.9, backlog `RS2`); its single borrowed object pointer
  is a product identity rule, not a domain set.

### 1.4 One-paragraph conclusion

**`appfw` owns the mechanics every product shares - `SelectionMode`, the modifier chord mapping, domain layouts and
the active-domain/retention-group transition, deterministic sparse and dense selection sets, and a generic change
delta - while each product owns what is selectable, how it is addressed and how it is drawn; products compose the
framework state machine with their own typed containers and expose typed selection APIs, never a type-erased
framework selection object.**

```mermaid
flowchart LR
    P["graphics::Picker<br/>ray / line hit"] --> V["product view<br/>typed selection + mapping"]
    M["appfw::SelectionMode<br/>domain layout / state"] --> P2["product selection state<br/>BrepSelection / ModelSelection"]
    S["appfw::SelectionSet / OrdinalSelectionSet<br/>change delta"] --> P2
    V --> P2
    P2 --> H["product highlight / panels / commands"]
    D["document / source / model"] -. "never owns selection" .- P2
```

## 2. Design Points

### 2.1 Selection belongs to the view; mechanics belong to `appfw`; picking belongs to `graphics` (G1, G2, G13)

- **What**: `graphics::Picker` returns a hit; a product view maps the hit to its own address. `appfw::Selection.hpp`
  provides domain-agnostic selection mechanics with no document, Qt, graphics, models or `brep` dependency (it uses
  only the windowing modifier-flags vocabulary for the modifier overload). Product modules own their domain enums,
  stored keys, visibility/picking adapters and highlight/panel/command wiring.
- **Why**: `G2`, `G13` - picking is a scene query, selection content is product view state, and generic mechanics
  are framework vocabulary. Putting selection state in `graphics` would make the renderer know products; putting it
  in `models`/`brep` would dirty content or couple generic data to one product; putting the shared rules in each
  product duplicates them.
- **Boundary**: no `appfw` selection registry, no global current selection, no `Selection.hpp` dependency on any
  product library. `graphics` remains pick-only (`graphics-scene.md` R1/D2 updated to point here).

### 2.2 Five concepts with one meaning each (G1, G4, G12)

- **What**:

  | Concept | Owner | Meaning |
  | --- | --- | --- |
  | selection mode | `appfw` | One of `Replace`, `Add`, `Remove`, `Toggle`: the set-algebra verb of one action. |
  | selection domain | product | A named kind of selectable thing (`SelectionDomain`: BrepStudio occurrence/body/vertex/edge/face/shell; MeshStudio part/triangle). |
  | selection group | product layout consumed by `appfw` | Domains whose selections coexist/retain when the active domain moves; different groups are mutually exclusive. |
  | active domain | `appfw::SelectionDomainState` | The domain a plain click or command targets; a value, not a second selection set. |
  | selection key / set | product + `appfw` containers | A product-typed value naming one selectable item; `SelectionSet<Key>` or `OrdinalSelectionSet` stores a domain's set deterministically. |
  | selection change | `appfw` | `{active domain changed} + per-domain content-changed bits`; products map it to their signals. |

- **Why**: `G1` - "pick kind", "element kind", "domain", "additive" previously overlapped; the table separates what
  is selected (domain/key), how one action modifies it (mode), and what changed (change). `G4` - a mode that cannot
  express `Remove` forces `additive` booleans and hides intent.
- **Boundary**: a domain is not an element type (`ElementKind` in Brep/Mesh is the sub-element table; `SelectionDomain`
  includes placements/points such as occurrence/part/triangle). A mode is not a domain and is never stored as a
  boolean.

### 2.3 The mode algebra is complete and `Remove` is a pure deletion (G3, G4, G11)

- **What**: `SelectionMode` has exactly `Replace`, `Add`, `Remove`, `Toggle`. `SelectionSet::apply()` and
  `OrdinalSelectionSet::apply()` implement them and return whether the set actually changed. `Remove` never switches
  the active domain and never clears another group; `Replace`/`Add`/`Toggle` address a domain and apply the group
  rule through `SelectionDomainState::prepareSelection()`. A mode that does not change the target set reports no
  domain change.
- **Why**: `G4` - "remove one selected face" must not turn into "switch to face mode and discard the part selection"
  when the face was not selected. `G11` - a view can tell an active-domain move from a content change and skip
  redraw/highlight work when no content changed.
- **Boundary**: empty-space clicks with `Replace` clear the active domain in the product view; modified empty clicks
  are no-ops (product policy, matching BrepStudio and MeshStudio). Mode mapping from modifiers is shared, clearing
  policy on empty hits is not.

### 2.4 Domain groups encode retention once; layouts are product data (G1, G5, G9)

- **What**: `SelectionDomainLayout<Domain, Group, DomainCount>` maps each dense domain enum value to a group.
  `SelectionDomainState` holds the active domain and implements:
  - `activate(target, clearDomain)`: no-op when target is active; otherwise leaves domains in the target's group
    untouched, calls `clearDomain` for every domain in other groups, marks cleared domains and the active change.
  - `prepareSelection(target, mode, clearDomain)`: for `Remove` returns an empty change and leaves active/others
    unchanged; for other modes clears other groups (even if target is already active), switches active when needed.
  - The `clearDomain` callback returns whether that domain actually had content, so the change bits are exact while
    storage policy stays product-owned.

  Current layouts:

  | Product | Domains | Layout |
  | --- | --- | --- |
  | BrepStudio | `Occurrence`, `Body`, `Vertex`, `Edge`, `Face`, `Shell` | `Occurrence` = Placement group; `Body` = Body group; the four element kinds = Element group |
  | MeshStudio | `Part`, `Triangle` | `Part` = Part group; `Triangle` = Triangle group (MeshStudio is mesh-only; B-rep element domains belong to BrepStudio) |

  Adding a product domain is one enum value + one layout slot; `appfw` needs no edit.
- **Why**: `G1`, `G5` - retention/exclusivity rules live in one place instead of being re-derived per operation.
  `G9` - a new product/domain plugs into the same state machine without changing the framework.
- **Boundary**: the framework owns the transition rule and change reporting, not the storage or the meaning of a
  domain. A product may keep an explicit product chord that leaves a non-target group non-empty (MeshStudio's
  `selectTriangleChord`); a following ordinary selection still clears that group through `prepareSelection`.

### 2.5 Deterministic sets with two storage policies (G4, G10)

- **What**:
  - `SelectionSet<Key, Compare>` stores sorted unique keys. Enumeration/equality are independent of click order;
    `assign()` normalizes a batch; `apply()` is the mode algebra; `values()` is a borrowed `std::span`.
  - `OrdinalSelectionSet` is a dense bitset over contiguous ordinals: one bit per ordinal (200,000 faces cost about
    25 KiB), tail bits beyond `size()` stay clear, out-of-range ordinals are ignored, `forEachSet()` visits in
    ascending order, and `apply()` implements the same mode algebra.
  - Product storage chooses the policy: BrepStudio's occurrence set uses `SelectionSet<OccurrencePath>` and its body
    set uses `SelectionSet<PlacedBody>`; its element sets stay owner-grouped vectors because a repeated
    `OccurrencePath` per element would be huge; MeshStudio's triangle set uses `SelectionSet<TriangleRef>`.
- **Why**: `G4` - deterministic enumeration makes selection comparison, highlights, tests and later operations
  predictable. `G10` - dense element tables need a bitset (Ctrl+A must not insert 200,000 sorted entries), while
  sparse stable-id/occurrence keys need a compact sorted set.
- **Boundary**: `SelectionSet` is not designed for dense tables and `OrdinalSelectionSet` is not durable identity;
  a product that uses an ordinal set pairs it with the revision/topology-map instance it came from. MeshStudio has no
  ordinal element domain today; the dense container remains for ordinal tables a product owns.

### 2.6 One change value maps to each product's signals (G4, G12)

- **What**: `SelectionChange<Domain, DomainCount>` carries one active-change bit and one content bit per domain,
  with `activeDomainChanged()`, `domainChanged(domain)`, `anyDomainChanged()`, `any()`, `mark*()` and `|=`/`|`.
  Product views translate it into their existing public signals:

  | Product | Change mapping |
  | --- | --- |
  | BrepStudio | `occurrenceSelectionChanged` / `bodySelectionChanged` / `elementSelectionChanged` helpers; one `selectionChanged` signal; view refreshes highlights when `anyDomainChanged()` |
  | MeshStudio | `hasNodeSelectionChange`→`selectionChanged`, `activeDomainChanged`→`activeSelectionDomainChanged`, `hasTriangleSelectionChange`→`triangleSelectionChanged` |

- **Why**: `G4` - the change value says exactly which domains changed, so a product view does not introspect a
  selection object before/after. `G12` - one value shape across products; no ad-hoc `{node, triangles, elements,
  active_kind}` struct duplicated in a product header.
- **Boundary**: signals and refresh policy stay product view API; `appfw` has no signal type of its own for
  selection and no observer registry.

### 2.7 Framework mechanics, typed product APIs (G4, G8, G13)

- **What**: the framework deliberately exposes no type-erased `SelectionView`, `SelectionService` or `AnyKey`.
  Each product view keeps typed methods and typed keys:
  - BrepStudio: `selectOccurrence(OccurrencePath, SelectionMode)`,
    `selectBody(PlacedBody, SelectionMode)`, `selectElement(ElementAddress, SelectionMode)`,
    `selectAllVisible()`, `clear*()`.
  - MeshStudio: `selectNode(index)`, `selectTriangle(entry, triangle, SelectionMode)`, `selectTriangleChord(...)`,
    `setActiveSelectionDomain()`, `clearSelection()`.
- **Why**: `G4` - an erased key/PIMPL universal interface would force dynamic allocation, runtime type checks and
  lowest-common-denominator operations, losing stable ids and typed addresses. `G8` - no second consumer needs a
  runtime-polymorphic selection interface; the shared mechanics already remove the duplicated semantics.
- **Boundary**: adding a product composes `SelectionDomainState`, `SelectionChange`, `SelectionSet` and
  `OrdinalSelectionSet` (or its own storage) with its own domain enum and address types; `appfw` does not gain a
  per-product adapter.

### 2.8 Modifier mapping is one helper; product quirks stay explicit (G6, G11)

- **What**: `selectionModeFor(bool control, bool shift)` and the `windowing::ModifierKey` overload are the one
  mapping (none=Replace, Shift=Add, Control=Toggle, Control+Shift=Remove). BrepStudio's view and Qt structure panel
  call the helper instead of keeping static copies. MeshStudio's view calls the `ModifierKey` overload; its Part-mode
  Control-click triangle chord uses the explicit `selectTriangleChord()` method (clears the node selection, edits the
  triangle set, leaves the active domain unchanged) instead of an `additive` flag.
- **Why**: `G6` - every product gets the same modifier semantics; `G11` - the product-specific chord has a name and
  a comment rather than a boolean interaction buried in click handling.
- **Boundary**: the chord is product behavior; the framework only provides the mode and domain state it uses. A
  future product with a different chord names it its own method and reuses the helpers.

### 2.9 Migration and compatibility (G3, G9)

- **What**: BrepStudio aliases `appfw::SelectionMode`, aliases `SelectionChange` and composes
  `SelectionDomainState`; MeshStudio uses `SelectionDomain`, `setActiveSelectionDomain`, `selectionDomainText` and
  `SelectionMode` (the old `PickKind`/`additive` names are gone). MeshStudio's B-rep element domains were removed with
  its B-rep support (`ADR-2026-12-27-meshstudio-is-mesh-only.md`); its selection state is `Part`/`Triangle` only.
- **Why**: `G3` - create/configure/select/observe reads the same in both products. `G9` - future products use the
  same header without linking a new module; the header is header-only templates/inline values in `vn::Appfw`.
- **Boundary**: this batch does not change `graphics::Picker`, `models::Model`, `brep` source types, document state
  or RobotStudio's object-pointer selection. RobotStudio waits for its multi-selection trigger (`RS2`).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Framework selection vocabulary | `SelectionMode`, `selectionModeFor(bool,bool)` and `selectionModeFor(ModifierKey)` | in place (`Selection.hpp`) |
| F2 | Domain layouts and state machine | `SelectionDomainLayout`, `SelectionDomainState` implement active-domain switching, retention groups and `Remove` purity | in place (`Selection.hpp`, `SelectionTest`) |
| F3 | Deterministic selection sets | `SelectionSet<Key>` sparse sorted-unique and `OrdinalSelectionSet` dense bitset both apply the mode algebra and report actual changes | in place (`Selection.hpp`, `SelectionTest`) |
| F4 | Generic change delta | `SelectionChange<Domain, DomainCount>` with exact active + per-domain bits, mapped by each view to its signals | in place (`Selection.hpp`, product views) |
| F5 | BrepStudio selection migration | `BrepSelection` uses `SelectionMode`, `SelectionSet<OccurrencePath>`, `SelectionSet<PlacedBody>`, `SelectionDomainState`, `SelectionChange`; occurrence, body and element groups; Remove no longer clears/switches | in place (`BrepElements.hpp`, `BrepSelectionModelTest`) |
| F6 | MeshStudio selection migration | `ModelSelection` uses `SelectionDomain` (`Part`/`Triangle`), `SelectionMode`, `SelectionSet<TriangleRef>`, `SelectionDomainState`, `SelectionChange`; explicit triangle chord; view/panel renamed | in place (`ModelSelection.hpp`, `ModelRenderView.hpp`, `ModelStructurePanel.hpp`, `ModelSelectionTest`) |
| F7 | Shared modifier mapping | Both products' views/panels use `selectionModeFor`; duplicated static helpers removed | in place |

### 3.2 F1 Selection vocabulary and modifier mapping

- **Behaviour**: `SelectionMode` has four values; `selectionModeFor()` maps Control+Shift→Remove, Control→Toggle,
  Shift→Add, otherwise Replace, for both Qt-panel-provided booleans and `windowing::ModifierKey`.
- **Constraints** (C1, C3): framework-owned; no product-specific modifier rules in the helper.
- **Requirements** (R1): one mapping for every product input surface.
- **Acceptance** (T1): `SelectionTest.SelectionModeMapsTheStandardModifierChord`; BrepStudio/MeshStudio click tests.

### 3.3 F2 Domain layouts and state machine

- **Behaviour**: a product defines one `SelectionDomainLayout` constexpr mapping dense domain values to groups;
  `SelectionDomainState` holds active domain and implements `activate()` (no-op on same domain, clears other groups)
  and `prepareSelection()` (`Remove` no-op; other modes clear other groups even when target is already active and
  switch active when needed). Clear callbacks return whether content changed; change bits are exact.
- **Constraints** (C2, C4, C5): dense enum precondition; group layout product-owned.
- **Requirements** (R2, R3): retention within group, exclusivity between groups, Remove purity.
- **Acceptance** (T1): `SelectionTest.DomainStateRetainsWithinOneGroupAndClearsOtherGroups`;
  `BrepSelectionModelTest.OccurrenceSelectionAppliesModesAndClearsElementDomain`,
  `BrepSelectionModelTest.ElementSelectionModesRetainOtherKindsAndDomainRules`,
  `BrepSelectionModelTest.RemoveNeverSwitchesDomainsOrClearsRetainedSets`;
  `ModelSelectionTest.PartAndTriangleDomainsStayExclusive`,
  `ModelSelectionTest.RemoveIsPureAndTheTriangleChordKeepsTheActiveDomain`.

### 3.4 F3 Deterministic selection sets

- **Behaviour**: `SelectionSet` keeps sorted unique keys; `apply` returns false on a true no-op; `assign` normalizes
  duplicates/order; `values()` returns a span. `OrdinalSelectionSet` is a dense bitset with tail trim; out-of-range
  ordinals ignored; `apply` implements modes; `forEachSet` enumerates ascending.
- **Constraints** (C5): deterministic order; no insertion-order identity; dense set paired with revision-local
  ordinals by its product owner.
- **Requirements** (R4): selection enumeration stable regardless of click order; dense full selection does not
  perform N container inserts.
- **Acceptance** (T1): `SelectionTest.SelectionSetAppliesEveryModeDeterministically`,
  `SelectionTest.OrdinalSelectionSetKeepsTailBitsClearAndAppliesModes`.

### 3.5 F4 Generic change delta

- **Behaviour**: `SelectionChange<Domain, DomainCount>` records active-domain change and one content bit per domain;
  `operator|=`/`|` accumulate partial transitions; products map bits to their existing signals and highlight/cache
  invalidation. Brep view refreshes highlights when any domain content changed; Mesh view emits one signal per
  changed public fact.
- **Constraints** (C6): generic change value has no Qt/signals; products own signals.
- **Requirements** (R5, R6): exact change bits; no signal/frame request when `any()` is false.
- **Acceptance** (T2): product view tests assert signals/highlight updates after selection, edit, prune, undo.

### 3.6 F5 BrepStudio selection migration

- **Behaviour**: `BrepSelection` keeps placement (`Occurrence`, `Body`) and element domains with stable source
  addresses; occurrence set is `SelectionSet<OccurrencePath>`, body set is `SelectionSet<PlacedBody>`, element
  storage stays owner-grouped sorted vectors; active/group transitions use `SelectionDomainState`; `SelectionChange`
  is the framework template alias over 6 domains; `selectOccurrence(Remove)`, `selectBody(Remove)` and
  `selectElement(Remove)` are pure deletions; selection retarget/prune/visibility remain product operations returning
  exact per-domain changes.
- **Constraints** (C1, C2, C7): selection stays view state; stable ids/occurrence path are the product identity;
  no display ordinal in selection.
- **Requirements** (R2, R3, R6, R8): shared-definition remap; hidden pruning; no mutation of document/source/model.
- **Acceptance** (T3): `BrepSelectionModelTest.*`, `BrepStudioTest.*`,
  `BrepSelectionModelTest.BodySelectionIsExclusiveAndRemoveIsPure`.

### 3.7 F6 MeshStudio selection migration

- **Behaviour**: `ModelSelection` owns the `Part` node singleton, the `Triangle` `SelectionSet<TriangleRef>`, the
  active domain and the two-group layout (`Part` and `Triangle` are exclusive); `Remove` is pure, the Part-mode
  triangle chord clears the node selection while keeping Part active, the structure panel combo/readout use
  `SelectionDomain` (`Part`/`Triangle`), and view signals map from generic change bits. MeshStudio is mesh-only: it
  has no face/edge domains, ordinal topology pairing or `Ctrl+A` element selection (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- **Constraints** (C1, C2, C7): selection is view state; triangle/node addresses are typed; no global selection.
- **Requirements** (R2, R3, R4, R6, R7): preserve the Ctrl-click chord and content-change clearing.
- **Acceptance** (T4): `ModelSelectionTest.*`, `ModelSceneTest.*`,
  `MeshStudioStructureTest.ThePanelListsTheNodesAndReadsTheSelection`,
  `MeshStudioTest.CtrlClickSelectsATriangleAndTheOverlayDoesNotStealThePick`.

### 3.8 F7 Shared modifier mapping

- **Behaviour**: `BrepRenderView` and `BrepStructurePanel` no longer define `selectionModeFor`; MeshStudio's
  `ModelRenderView` maps `event.modifiers` through `appfw::selectionModeFor`; right/other modifiers fall back to
  Replace as documented.
- **Constraints** (C1, C3): mapping one place.
- **Requirements** (R1): same modifier semantics across views and panels.
- **Acceptance** (T1, T3, T4): mode-mapping unit test and click/panel tests.

## 4. Public Interface

| Interface | Contract | Notes |
| --- | --- | --- |
| `SelectionMode` | `Replace`, `Add`, `Remove`, `Toggle` | framework enum, fixed `std::uint8_t` |
| `selectionModeFor(bool, bool)` / `selectionModeFor(ModifierKey)` | standard modifier chord to mode | header-only constexpr; Qt panels map their flags to the two booleans |
| `SelectionChange<Domain, DomainCount>` | active + per-domain change bits, `mark*`, `|=`/`|` | product aliases with its domain enum/count |
| `SelectionDomainLayout<Domain, Group, DomainCount>` | constexpr domain→group mapping, `groupOf`, `sameGroup` | dense domain enum precondition |
| `SelectionDomainState<Domain, Group, DomainCount>` | active domain + `activate`/`prepareSelection` with clear callback | framework transition rule; storage stays product |
| `SelectionSet<Key, Compare>` | sorted unique keys; `apply(mode,key)`, `insert/erase/assign/clear/contains/values` | sparse deterministic container |
| `OrdinalSelectionSet` | dense bitset; `resize/clear/set/toggle/apply/test/setAll/count/forEachSet` | dense deterministic container; tail bits clear |
| BrepStudio aliases | `SelectionMode = appfw::SelectionMode`, `SelectionChange = appfw::SelectionChange<SelectionDomain,6>`, domain layout, `occurrenceSelectionChanged`/`bodySelectionChanged`/`elementSelectionChanged` | `BrepElements.hpp` |
| MeshStudio aliases | `SelectionMode = appfw::SelectionMode`, `SelectionChange = appfw::SelectionChange<SelectionDomain,2>`, `hasNodeSelectionChange`/`hasTriangleSelectionChange` | `ModelSelection.hpp`; domains are `Part` and `Triangle` (mesh-only product) |
| `ModelRenderView` selection API | `activeSelectionDomain()`, `setActiveSelectionDomain()`, `selectNode()`, `selectTriangle(entry, triangle, SelectionMode)`, `selectTriangleChord()`, signals `selectionChanged`, `activeSelectionDomainChanged`, `triangleSelectionChanged` | product view adapter over `ModelSelection` |
| `ModelStructurePanel` domain API | `selectionDomainText()`, `setSelectionDomain(SelectionDomain)` | renamed from pick-kind spellings |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` Picking is a graphics mechanism (`Picker`); selection mechanics live in `appfw::Selection.hpp`; product
  identities/visibility/highlight/commands stay in the product. No selection state enters `graphics`.
- `C2` Selection is view state; it is never stored on `Document`, `Assembly`/`Body`/`Topology`, `models::Model`,
  `models::Mesh` or `graphics::Geometry`, never saved and never dirties a document.
- `C3` Modes are complete (`Replace`, `Add`, `Remove`, `Toggle`); `Remove` is a pure deletion that never changes the
  active domain or clears other domains; other modes follow the product's domain-group rule.
- `C4` A product's domain enum is dense from zero and its `DomainCount` matches; its layout is one constexpr mapping.
- `C5` Framework sets have deterministic enumeration: sparse sets sorted unique by `Compare`; dense sets ascending
  ordinals with tail bits clear and out-of-range ordinals ignored.
- `C6` `Selection.hpp` is header-only and domain-agnostic: no Qt, graphics, models, brep or product dependency; it
  depends only on the windowing modifier-flags vocabulary for the modifier overload.
- `C7` Selection keys are product-typed values; no type-erased key, global registry or universal `SelectionView`
  interface enters the framework.
- `C8` Framework change values carry exact changed facts; product views map them to public signals and refresh
  visuals/frames only when content changed.

### 5.2 Requirements (R#)

- `R1` The standard modifier chord maps identically in every product view/panel through one function.
- `R2` `Replace`/`Add`/`Toggle` clear other domain groups and select their domain; within one group switching keeps
  every domain's set; `Remove` only mutates its domain.
- `R3` Activating a domain in the same group retains all sets; activating a domain in another group clears other
  groups and reports exactly which domains changed.
- `R4` Selection enumeration is deterministic regardless of click order; dense full selection costs O(n/64) memory
  and enumeration, not N vector inserts.
- `R5` Selecting, clearing, hiding-pruning and edit-retargeting never mutate the document/source/model and produce no
  change when nothing selected changed.
- `R6` A product view emits its signals/highlight refresh only for the facts named by the change value; `Remove` on
  an absent key is a no-op.
- `R7` Product-specific behavior (BrepStudio hidden pruning/ElementMap retarget; MeshStudio Part/Triangle domains and
  Part-mode triangle chord) is preserved and tested; MeshStudio has no B-rep element/topology-pairing state
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- `R8` Adding a domain to a product touches its domain enum/layout/storage and typed API only; `appfw` needs no
  change.

### 5.3 Invariants (N#)

- `N1` A `SelectionDomainLayout` has one group per dense domain value; `groupOf` is a direct indexed lookup.
- `N2` `SelectionDomainState::activate` is a no-op when the target is already active; `prepareSelection` for
  `Remove` is empty; for other modes it clears every non-target group even when target stays active.
- `N3` `clearAll()` clears every selection set and keeps the active domain.
- `N4` A product chord may leave a non-active domain set non-empty (MeshStudio Part-mode triangles); `Remove` on the
  chord does not clear other domains; the next ordinary selection clears other groups.
- `N5` `SelectionSet` never stores duplicate keys and preserves sort order after every mutator; `OrdinalSelectionSet`
  tail bits beyond `size()` stay clear.
- `N6` `SelectionChange::domainChanged(domain)` means the set content actually changed; `activeDomainChanged()`
  means the active value moved; `any()` is their OR.
- `N7` No framework selection registry exists; each view owns its selection state and its state dies with the view.
- `N8` Product view signal names remain public product API (for example `selectionChanged`/
  `triangleSelectionChanged`/`activeSelectionDomainChanged` in MeshStudio; BrepStudio's selection signals); the
  framework's change value is internal data.

## 6. Caveats and Traps

### 6.1 P1 Selection state pushed into `graphics`, `models` or the document

- **How it fails**: selection becomes content (dirtying the document, saved in files, invalidating caches) or renderer
  state that cannot represent product identities.
- **How to detect it**: selection fields on `Model`, `Geometry`, `Assembly` or a dirty flag set by a click; a
  framework registry holding current selection.
- **How to prevent it**: keep picking in `graphics`, mechanics in `appfw`, state and typed APIs in product views
  (2.1, C1/C2).

### 6.2 P2 `additive` booleans and `PickKind` return

- **How it fails**: a product cannot express `Remove`; "Part/Face/Edge/Triangle" mixes an interaction mode with an
  element type and forces switch branches when a new domain appears.
- **How to detect it**: `bool additive`, `PickKind`, or a `SelectionMode` redefined in a product header.
- **How to prevent it**: use `appfw::SelectionMode` with `SelectionMode::*`, product `SelectionDomain` enum plus
  `ElementKind` for element tables, and `SelectionDomainLayout` for groups (2.2, 2.4, 2.9).

### 6.3 P3 `Remove` switches the domain or clears another group

- **How it fails**: Ctrl+Shift-click on an unselected face while a part is selected clears the part selection and
  switches the active domain; selection composition becomes order-dependent.
- **How to detect it**: a `Remove` call that emits active-domain or other-domain change bits; tests not covering
  absent-key remove.
- **How to prevent it**: `prepareSelection()` returns empty for `Remove`, product methods call it before mutating and
  only mark the addressed domain when the set changed (2.3, 3.3, N2).

### 6.4 P4 Active domain is assumed to imply other groups are empty

- **How it fails**: after a product chord leaves Triangle non-empty with Part active, selecting a node assumes nothing
  else must be cleared; the stale triangle set later drives a command or highlight.
- **How to detect it**: `prepareSelection` not called on active-domain item selection; chord leaves another group
  set and next normal selection doesn't clear it.
- **How to prevent it**: `prepareSelection()` always clears non-target groups for `Replace`/`Add`/`Toggle` even when
  target is already active; the chord is an explicit product method (N2/N4, `ModelSelectionTest.SelectionModes...`).

### 6.5 P5 Ordinals become durable identity

- **How it fails**: an ordinal from an `OrdinalSelectionSet` or a revision-local topology map is stored across a
  content change and now addresses different geometry.
- **How to detect it**: selection survives a content/map revision change without clearing; a direct ordinal is used
  without the paired map.
- **How to prevent it**: pair ordinal selection with the revision/topology-map instance that produced it and clear on
  replacement or invalidation. BrepStudio uses stable `ElementId` + occurrence owner and `ElementMap` retarget
  (`brepstudio.md` 2.4, `brep-source.md` 2.6); MeshStudio clears triangle selection on every content change and has
  no ordinal element domain (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).

### 6.6 P6 Duplicated modifier mapping

- **How it fails**: a view and its panel map Shift/Ctrl differently; a new product copies one of them.
- **How to detect it**: static `selectionModeFor` helpers in product headers or `if (shift) ...` inside click
  handlers.
- **How to prevent it**: call `appfw::selectionModeFor`; product panels pass `control`/`shift` booleans (F1, F7).

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Put selection sets/modes/highlight state in `graphics` | Renderer would know product identities/highlights; picking stays a scene query; conflicts with `graphics-scene.md` R1/D2 (`G2`, `G13`) | `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` |
| D2 | Put selection state on `models::Model`, `Geometry` or document/source | A click would dirty/save content and pollute every generic consumer (`G2`, `G13`, `G14`) | `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` |
| D3 | Leave each product to implement mode/domain/sets again | Two products already drifted on `additive`/`PickKind`/`Remove`/modifier mapping; second bug class comes from duplicated rules (`G1`, `G5`, `G6`) | `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` |
| D4 | One type-erased `SelectionView`/`SelectionService` in `appfw` | Loses product-typed addresses, forces dynamic allocation/type checks and a lowest-common-denominator API; no consumer needs runtime polymorphism (`G4`, `G8`, `G10`) | `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` |
| D5 | One generic `SelectionSet<ElementAddress>` for every product | BrepStudio groups placed-body context to avoid repeating occurrence paths; dense ordinal tables need a bitset (`OrdinalSelectionSet`), sparse stable-id keys need a sorted set; storage policy is product cost (`G10`, `G14`) | — |
| D6 | Keep product-local `PickKind`/`additive` aliases alongside new names | Two spellings for one concept drift and hide the migration; pre-release product headers can move cleanly (`G1`, `G6`) | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | Framework mode mapping, domain layout/state machine (activation, retention, Remove purity, same-active clearing), sparse/dense sets and mode algebra are covered without a product/Qt dependency | `tests/test_appfw/SelectionTest.cpp`: `SelectionModeMapsTheStandardModifierChord`, `SelectionSetAppliesEveryModeDeterministically`, `OrdinalSelectionSetKeepsTailBitsClearAndAppliesModes`, `DomainStateRetainsWithinOneGroupAndClearsOtherGroups`; `./build/bin/test_appfw --gtest_filter=SelectionTest.*` |
| T2 | Product views map generic change bits to their signals; highlight/frame updates only on content change | `tests/test_gui/BrepSelectionModelTest.*`, `tests/test_gui/BrepStudioTest.*`, `tests/test_gui/ModelSelectionTest.*`, `tests/test_gui/ModelSceneTest.*`, `tests/test_gui/MeshStudioTest.*` |
| T3 | BrepStudio selection uses stable owner/address identity, placement/element groups, pure Remove, visibility prune and edit retarget through framework mechanics | `tests/test_gui/BrepSelectionModelTest.cpp` (`OccurrenceSelectionAppliesModesAndClearsElementDomain`, `ElementSelectionModesRetainOtherKindsAndDomainRules`, `RemoveNeverSwitchesDomainsOrClearsRetainedSets`, `ElementStorageIsDeterministicAndRetargetsOnlyEditedBody`, `BodySelectionIsExclusiveAndRemoveIsPure`), `BrepStudioTest.*` |
| T4 | MeshStudio selection uses `SelectionDomain`/`SelectionMode` with Part/Triangle exclusive groups, pure Remove, the triangle chord keeping Part active and deterministic triangle storage | `tests/test_gui/ModelSelectionTest.cpp`, `tests/test_gui/ModelSceneTest.cpp`, `tests/test_gui/MeshStudioStructureTest.cpp` (`ThePanelAndKeysSwitchPartAndTriangleDomains`), `tests/test_gui/MeshStudioTest.cpp` (`CtrlClickSelectsATriangleAndTheOverlayDoesNotStealThePick`) |
| T5 | Existing product suites and the full filtered GUI selection suites remain green | `test_appfw`, `test_gui` filtered selection suites, `test_brepstudio`, `test_meshstudio` |

## 9. Status and Evolution

### 9.1 Current Status

`src/fw/appfw/sdk/vine/appfw/Selection.hpp` implements `SelectionMode`, modifier mapping, `SelectionChange`,
`SelectionDomainLayout`, `SelectionDomainState`, `SelectionSet` and `OrdinalSelectionSet`. BrepStudio's
`BrepSelection` and MeshStudio's `ModelSelection` use these mechanics; the view/panel APIs use consistent
`SelectionDomain`/`SelectionMode` vocabulary and shared modifier mapping. RobotStudio's single-object pointer
selection (`selected_`, `selectedLink_`, `selectedVisual_`) remains product-local until multi-selection `RS2`; it
does not duplicate the domain/mode machinery because it selects one object identity at a time.

### 9.2 Known Gaps and Backlog

- Multi-selection and a domain layout for RobotStudio wait for `RS2` (`robotstudio.md` 2.9; `.ai/backlog/robotstudio.md`).
- Box/window selection and hover preselection remain a picking/product query (`graphics-interaction.md`; `BS7` for
  BrepStudio), not a framework selection state.
- B-rep selection/display lives in BrepStudio over its source addresses; there is no second B-rep product viewer to
  extract a shared abstraction for (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).

### 9.3 Compatibility and Migration

- `appfw/Selection.hpp` is additive and header-only; no plugin ABI bump is needed for the inline/template types.
- Product plugin headers are pre-release plugin-private code: MeshStudio renamed `PickKind`→`SelectionDomain`,
  `activePickKind`→`activeSelectionDomain`, `setActivePickKind`→`setActiveSelectionDomain`,
  `activePickKindChanged`→`activeSelectionDomainChanged`, `setPickKind`→`setSelectionDomain`,
  `pickKindText`→`selectionDomainText`, and `bool additive` parameters were replaced by `SelectionMode`; tests and
  docs moved with them. BrepStudio's `SelectionMode` is now an alias of `vn::appfw::SelectionMode` and its
  `SelectionChange` is the framework template alias; `SelectionChange` fields were replaced by per-domain queries
  and helpers.
- Behavior change: `BrepSelection::selectElement(Remove)` and other product `Remove` operations are pure deletions (no
  active switch, no cross-group clear); BrepStudio adds `SelectionDomain::Body` (value 5) as its own exclusive group
  and grows `SelectionChange` to 6 domains, with body rows selecting placed bodies; `SelectionSet` enumerates keys in
  sorted order; MeshStudio's triangle/node selection uses the full `SelectionMode` chord mapping (Shift adds, Ctrl
  toggles, Ctrl+Shift removes) while plain click still replaces and the Part-mode Ctrl triangle chord still keeps
  Part active. MeshStudio's B-rep element domains and topology pairing were removed with its B-rep support
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- `graphics::Picker`, `models::Model`, `brep` source types and document/undo contracts are unchanged.

## 10. References

### 10.1 Code

- Framework mechanics: `src/fw/appfw/sdk/vine/appfw/Selection.hpp`, tests `tests/test_appfw/SelectionTest.cpp`.
- BrepStudio selection: `src/apps/brepstudio/plugins/brepstudio/src/BrepElements.hpp`,
  `BrepRenderView.hpp`, `BrepStructurePanel.hpp`; tests `tests/test_gui/BrepSelectionModelTest.cpp`,
  `tests/test_gui/BrepStudioTest.cpp`.
- MeshStudio selection: `src/apps/meshstudio/plugins/meshstudio/src/ModelSelection.hpp`,
  `ModelRenderView.hpp`, `ModelStructurePanel.hpp`, `ModelScene.hpp`; tests `tests/test_gui/ModelSelectionTest.cpp`,
  `tests/test_gui/ModelSceneTest.cpp`, `tests/test_gui/MeshStudioStructureTest.cpp`.
- Shared product identity for BrepStudio: `src/base/brep/sdk/vine/brep/Address.hpp`.

### 10.2 Documents and ADRs

- `graphics-interaction.md` 2.5, 2.7 (picking protocol; no selection state in the tool protocol).
- `graphics-scene.md` 2.6, R1/D2 (picking is mechanism; selection/highlight not in graphics).
- `brepstudio.md` 2.4 (assembly/occurrence selection, domain/mode, owner-map and highlight plan).
- `brep-source.md` 2.4 (stable element identity and address).
- `meshstudio.md` 2.12, 2.22 and `meshstudio-editing.md` 2.1-2.6.
- `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md`.
- `../decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
  `../decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`,
  `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md`.

### 10.3 External Sources

- Blender/FreeCAD/Unity/Unreal selection sets and edit-mode selection domains as industry references: selection is a
  product domain concept with explicit selectable element kinds, set operations and mode modifiers; renderers expose
  picking/ID queries only.
- Standard desktop selection semantics: plain click replace, Shift add, Ctrl toggle, Ctrl+Shift remove, empty click
  clears active selection.
