# ADR-2026-12-26: Selection mechanics are framework mechanics; selection content stays product view state

- Status: accepted (landed in `appfw/Selection.hpp`, adopted by BrepStudio and MeshStudio; picking stays in `graphics`; RobotStudio single-object selection remains product-local until `RS2`)
- Date: 2026-12-26
- Related: `../design/appfw-selection.md`, `../design/graphics-scene.md` 2.6 / R1 / D2,
  `../design/graphics-interaction.md` 2.7, `../design/brepstudio.md` 2.4,
  `../design/brep-display.md` 2.6, `../design/meshstudio.md` 2.12 / 2.22,
  `.ai/decisions/ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`,
  `.ai/decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md`

## Background

The repository previously stated "selection is business, not the framework" while instructing that picking is a
mechanism (`graphics-scene.md` D2, `graphics-interaction.md` 2.7, `ADR-2026-12-04`). That decision remains correct
for `graphics`: the renderer must not own selection state, highlight visuals or product identities.

In practice, two products then each wrote the same selection mechanics by hand and drifted:

- MeshStudio used `PickKind { Part, Face, Edge, Triangle }` mixing active interaction target with domain, `bool
  additive` instead of a mode, a private bitset, and a `SelectionChange` with ad-hoc fields; it could not express
  `Remove` or report domain-exact changes.
- BrepStudio had a better `SelectionDomain`/`SelectionMode`/`SelectionChange` vocabulary but duplicated modifier
  mapping in its view and Qt panel, hand-rolled sets, and its `selectElement(Remove)` still cleared other domains and
  switched the active domain.
- Both products copied the same retention/exclusivity rules (`Face`/`Edge` retained, placement/point groups exclusive)
  into branches that could disagree.
- The trigger in the graphics backlog (`T2`: "several call sites each rewrite the same selection and highlight") was
  satisfied for the shared selection mechanics.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Put selection state in `graphics` | One location for every view | Renderer would know product identities/highlights; conflicts with picker/tool boundary and `graphics-scene.md` D2 (`G2`, `G13`) |
| B. Put selection on `models::Model`, `Geometry` or document/source | Commands could read selection without a view | A click dirties/saves content; every generic consumer carries selection (`G2`, `G13`, `G14`) |
| C. Keep selection mechanics product-local | No new framework surface | Duplicated modes/domains/change/sets/modifier mapping already drifted; next product repeats the bug class (`G1`, `G5`, `G6`) |
| D. One type-erased framework `SelectionView`/`SelectionService` | Product views share one runtime interface | Loses typed keys/addresses, forces dynamic allocation/type checks and lowest-common-denominator operations; no second consumer needs runtime polymorphism (`G4`, `G8`, `G10`) |
| E. Domain-agnostic mechanics in `appfw`; product-owned typed state | Shares modes, group rules, deterministic sets, change deltas and modifier mapping; keeps identities/visibility/highlight/picking product-owned | Small framework header and product migration; products still write typed view methods and adapters |

## Decision

Choose **E**:

1. **`appfw/Selection.hpp` owns selection mechanics only**:
   - `SelectionMode { Replace, Add, Remove, Toggle }` and `selectionModeFor(bool control, bool shift)` /
     `selectionModeFor(ModifierKey)`.
   - `SelectionChange<Domain, DomainCount>` with an active-domain bit and one exact content-change bit per domain.
   - `SelectionDomainLayout<Domain, Group, DomainCount>` (dense domain enum → retention group) and
     `SelectionDomainState` (`activate` / `prepareSelection` with a clear callback), so retention/exclusivity and
     `Remove` purity are implemented once.
   - Deterministic containers `SelectionSet<Key, Compare>` (sorted unique sparse) and `OrdinalSelectionSet` (dense
     bitset, tail-safe, ascending enumeration), both applying the shared mode algebra and returning whether they
     changed.
2. **Products own content and typed APIs.** A product defines its domain enum/layout, address/key types, storage
   policy, visibility/opening/prune/retarget policy and highlight; its view exposes typed methods and maps the generic
   change value to its existing signals. No type-erased key, global selection registry or universal selection
   interface is added (`G4`, `G8`, `G13`).
3. **Selection remains view state.** It is never stored on `Document`, `Assembly`/`Body`/`Topology`, `models::Model`,
   `Mesh` or `graphics::Geometry`, is never saved and never dirties a document.
4. **`graphics` keeps picking as its only selection-adjacent mechanism.** `Picker` returns a hit; no selection state
   enters `graphics` (the new ADR supersedes only the "no framework selection mechanics" reading of earlier design
   text; `graphics-scene.md` D2/R1 remain true for `graphics`).
5. **Rename MeshStudio selection vocabulary to the shared concepts** (`PickKind`→`SelectionDomain`,
   `activePickKind`→`activeSelectionDomain`, `additive`→`SelectionMode`) and migrate BrepStudio's `SelectionMode`/
   `SelectionChange` to framework aliases. `Remove` is a pure deletion in both products; MeshStudio's Part-mode
   triangle chord is an explicit product method (`selectTriangleChord`) preserving Part as active.

## Consequences

- Good:
  - One definition of modes, domain retention, deterministic set semantics and modifier mapping; both products'
    tests and panels agree.
  - `Remove` no longer clears unrelated domains or switches the active domain; change bits drive signals/highlight
    refresh exactly.
  - Future product domains/products reuse the header without a new module or runtime abstraction; storage policy
    remains product-owned (sparse vs dense).
  - `graphics::Picker`, `models::Model`, `brep` source types and document/undo contracts are unchanged.
- Bad / cost:
  - Product view/panel headers and tests were renamed to the shared selection vocabulary (`PickKind`/`additive`
    removed); plugins must recompile (pre-release private product headers).
  - `SelectionChange<Domain, DomainCount>` requires a dense domain enum and an explicit count; adding a domain
    touches its product layout/storage but not `appfw`.
  - The framework now has a small selection-adjacent header; its scope must stay mechanics-only or it becomes a
    second selection model. Future features such as box selection remain picking/product work.
- Trigger (when to reopen):
  - A second consumer needs a runtime-polymorphic selection view across plugins; or RobotStudio multi-selection
    (`RS2`) needs a pointer/identity key that does not fit `SelectionSet`/`OrdinalSelectionSet`; or selection mechanics
    need cross-view coordination (a process-wide selection service) — each needs its own design and ADR.

## Evidence

- Framework header and tests: `src/fw/appfw/sdk/vine/appfw/Selection.hpp`,
  `tests/test_appfw/SelectionTest.cpp`.
- Product adapters: `src/apps/brepstudio/plugins/brepstudio/src/BrepElements.hpp`,
  `ModelRenderView.hpp`, `BrepStructurePanel.hpp`; `src/apps/meshstudio/plugins/meshstudio/src/ModelSelection.hpp`,
  `ModelRenderView.hpp`, `ModelStructurePanel.hpp`; tests `tests/test_gui/BrepSelectionModelTest.cpp`,
  `tests/test_gui/ModelSelectionTest.cpp`, `tests/test_gui/ModelElementsTest.cpp`,
  `tests/test_gui/BrepSelectionTest.cpp`.
- Prior boundaries: `.ai/design/graphics-scene.md` 2.6 R1/D2, `.ai/design/graphics-interaction.md` 2.7,
  `.ai/design/brep-display.md` 2.6, `.ai/design/meshstudio.md` 2.12/2.22.
- Full design: `.ai/design/appfw-selection.md`.

> **Correction (2026-12-30)**: RobotStudio now composes the shared mechanics too: `SceneSelection` owns `Object`
> (`const SceneObject*`) and `Link` (`LinkAddress`) domains through `SelectionDomainState`, `SelectionSet` and
> `SelectionChange`, and `SceneRenderView` implements `SelectionDomains`/`SelectionSummary` (`robotstudio.md` 2.9,
> `F35`). The framework boundary and the single-selection contract of the product's panels are unchanged; only
> RobotStudio's multi-selection interaction, multi-subject panels and gizmo remain backlog `RS2`.
