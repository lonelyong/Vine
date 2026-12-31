# Selection mechanics: one framework vocabulary, product-owned selection

> **Status**: current (domain-agnostic selection mechanics in `appfw/Selection.hpp`; BrepStudio, MeshStudio and
> RobotStudio compose the shared modes, domain layout/state machine, deterministic sets and change delta; the
> selection-domain view ability, its selection-summary ability and the shared status presenter in 2.10-2.11 are landed
> and all three views implement them; RobotStudio's multi-selection interaction remains `RS2`, see 9.1/9.3)
> **Last verified**: 2026-12-31
> **Scope**: the domain-agnostic selection vocabulary and mechanics in `vn::appfw`: `SelectionMode` and modifier
> mapping, selection domains and retention groups, the active-domain state machine, deterministic sparse/dense
> selection sets, the generic change delta, the view ability that offers a view's selectable domains, its shared
> status presenter, and how product views map the mechanics to typed APIs and signals. It excludes ray/scene picking
> (`graphics-interaction.md` 2.5), highlight visuals (`brepstudio.md` 2.4, `meshstudio-editing.md` 2.3), product
> selection identities and domains (`brep-source.md` 2.4, `brepstudio.md` 2.4, `meshstudio-editing.md` 2.1),
> documents/undo, and commands.
> **Sources**: `src/fw/appfw/sdk/vine/appfw/Selection.hpp`,
> `src/fw/appfw/sdk/vine/appfw/gui/SelectionSummary.hpp`,
> `src/apps/brepstudio/plugins/brepstudio/src/BrepSelection.hpp`,
> `src/apps/brepstudio/plugins/brepstudio/src/BrepRenderView.hpp`,
> `src/apps/brepstudio/plugins/brepstudio/src/BrepStructurePanel.hpp`,
> `src/apps/meshstudio/plugins/meshstudio/src/MeshSelection.hpp`,
> `src/apps/meshstudio/plugins/meshstudio/src/MeshRenderView.hpp`,
> `src/apps/meshstudio/plugins/meshstudio/src/MeshStructurePanel.hpp`,
> `tests/test_appfw/SelectionTest.cpp`, `tests/test_gui/BrepSelectionModelTest.cpp`,
> `tests/test_gui/MeshSelectionTest.cpp`, `tests/test_gui/MeshSceneTest.cpp`,
> `.ai/decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md`,
> `.ai/decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`,
> `.ai/decisions/ADR-2026-12-27-selection-domain-is-a-view-ability.md`.
> **Backlog**: `../backlog/appfw-selection.md`; `../backlog/graphics.md` `T2` (closed by this page for the shared
> mechanics; picking stays in `graphics`).

## 1. Overview

### 1.1 Problem and background

Two products implemented selection side by side with incompatible vocabularies:

- MeshStudio's `MeshSelection` used a `PickKind { Part, Face, Edge, Triangle }` that mixed the interaction target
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
- One view ability for offering, reading and switching a view's selection domains, with one ordered option table per
  product, and a second small view ability for the active selection's display summary; one shared presenter drives
  two status items: the icon-only mode button in the right stable-action zone and the summary readout in the left
  variable/readout zone. No product domain enum crosses the framework boundary, and the structure panels carry no
  selection/domain readout.

### 1.3 Non-goals

- No picking, raycast or box/window query in this layer (`graphics-interaction.md` 2.5): MeshStudio's box selection
  composes `graphics::Picker::pickRegion()` with a product resolver and this layer's shared `SelectionMode` mechanics
  (`meshstudio-box-selection.md`), so no selection query or gesture type enters `appfw`.
- No highlight rendering, overlay geometry, material switch or scene construction (product-owned; see
  `brepstudio.md` 2.4 and `meshstudio-editing.md` 2.3).
- No product identities, domains, stable-id maps, visibility rules or edit retargeting; those stay in `brep`,
  `brepstudio` and `meshstudio`.
- No document history, undo, persistence or dirty state.
- No global selection service/registry and no type-erased `SelectionView` interface across products.
- No multi-selection INTERACTION or gizmo for RobotStudio yet (`robotstudio.md` 2.9, backlog `RS2`); its selection
  state already uses the shared mechanics over `Object`/`Link` domains, and its panels stay singular until that
  interaction lands.
- No framework `SelectionDomain` enum, no global selection-domain service or persisted domain preference, and no
  selection-domain command/CLI entry yet (backlog `appfw-selection.md` T1).

### 1.4 One-paragraph conclusion

**`appfw` owns the mechanics every product shares - `SelectionMode`, the modifier chord mapping, domain layouts and
the active-domain/retention-group transition, deterministic sparse and dense selection sets, and a generic change
delta - while each product owns what is selectable, how it is addressed and how it is drawn; products compose the
framework state machine with their own typed containers and expose typed selection APIs, never a type-erased
framework selection object.**

```mermaid
flowchart LR
    P["graphics::Picker<br/>ray / line hit"] --> V["product view<br/>typed selection + mapping"]
    M["appfw::SelectionMode<br/>domain layout / state"] --> P2["product selection state<br/>BrepSelection / MeshSelection / SceneSelection"]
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
  | selection domain | product | A named kind of selectable thing (`SelectionDomain`: BrepStudio occurrence/body/vertex/edge/face/shell; MeshStudio node/triangle). |
  | selection group | product layout consumed by `appfw` | Domains whose selections coexist/retain when the active domain moves; different groups are mutually exclusive. |
  | active domain | `appfw::SelectionDomainState` | The domain a plain click or command targets; a value, not a second selection set. |
  | selection key / set | product + `appfw` containers | A product-typed value naming one selectable item; `SelectionSet<Key>` or `OrdinalSelectionSet` stores a domain's set deterministically. |
  | selection change | `appfw` | `{active domain changed} + per-domain content-changed bits`; products map it to their signals. |

- **Why**: `G1` - "pick kind", "element kind", "domain", "additive" previously overlapped; the table separates what
  is selected (domain/key), how one action modifies it (mode), and what changed (change). `G4` - a mode that cannot
  express `Remove` forces `additive` booleans and hides intent.
- **Boundary**: a domain is not an element type (`ElementKind` in Brep is the sub-element table; `SelectionDomain`
  also includes placements, structural nodes and whole primitives such as occurrence/node/triangle). A mode is not a
  domain and is never stored as a boolean.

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
  | MeshStudio | `Node`, `Triangle` | `Node` = Node group; `Triangle` = Triangle group (MeshStudio is mesh-only; B-rep element domains belong to BrepStudio) |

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
  | MeshStudio | `hasNodeSelectionChange`→`selectionChanged`, `activeDomainChanged`→the `SelectionDomains` event (the product's own `activeSelectionDomainChanged` signal is retired), `hasTriangleSelectionChange`→`triangleSelectionChanged` |
  | RobotStudio | `hasObjectSelectionChange` / `hasLinkSelectionChange` helpers; one `selectionChanged` signal; `activeDomainChanged`→the `SelectionDomains` event; view refreshes highlights when `anyDomainChanged()` |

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
    `activeDomain()`, `setActiveDomain(SelectionDomain)`, `clearSelection()`.
  - RobotStudio: `selectObject(const SceneObject*, SelectionMode)`, `selectLink(LinkAddress, SelectionMode)`,
    `selectedObjects()`, `selectedLinks()`, `activeDomain()`, `setActiveDomain(SelectionDomain)`, `clearSelection()`;
    its headless `SceneSelection` owns the `Object`/`Link` sets and `prune()` over rebuilds.
- **Why**: `G4` - an erased key/PIMPL universal interface would force dynamic allocation, runtime type checks and
  lowest-common-denominator operations, losing stable ids and typed addresses. `G8` - no second consumer needs a
  runtime-polymorphic selection interface; the shared mechanics already remove the duplicated semantics.
- **Boundary**: adding a product composes `SelectionDomainState`, `SelectionChange`, `SelectionSet` and
  `OrdinalSelectionSet` (or its own storage) with its own domain enum and address types; `appfw` does not gain a
  per-product adapter.

### 2.8 Modifier mapping is one helper; product quirks stay explicit (G6, G11)

- **What**: `selectionModeFor(bool control, bool shift)` and the `windowing::ModifierKey` overload are the one
  mapping (none=Replace, Shift=Add, Control=Toggle, Control+Shift=Remove). BrepStudio's view and Qt structure panel
  call the helper instead of keeping static copies. MeshStudio's view calls the `ModifierKey` overload; its Node-mode
  Control-click triangle chord uses the explicit `selectTriangleChord()` method (clears the node selection, edits the
  triangle set, leaves the active domain unchanged) instead of an `additive` flag.
- **Why**: `G6` - every product gets the same modifier semantics; `G11` - the product-specific chord has a name and
  a comment rather than a boolean interaction buried in click handling.
- **Boundary**: the chord is product behavior; the framework only provides the mode and domain state it uses. A
  future product with a different chord names it its own method and reuses the helpers.

### 2.9 Migration and compatibility (G3, G9)

- **What**: BrepStudio aliases `appfw::SelectionMode`, aliases `SelectionChange` and composes
  `SelectionDomainState`; MeshStudio uses `SelectionDomain`, `activeDomain()`, `setActiveDomain(SelectionDomain)`,
  `selectionDomainText()` and `SelectionMode` (the old `PickKind`/`additive` names are gone). MeshStudio's B-rep element domains were removed with
  its B-rep support (`ADR-2026-12-27-meshstudio-is-mesh-only.md`); its selection state is `Node`/`Triangle` only.
- **Why**: `G3` - create/configure/select/observe reads the same in both products. `G9` - future products use the
  same header without linking a new module; the header is header-only templates/inline values in `vn::Appfw`.
- **Boundary**: this batch does not change `graphics::Picker`, `models::Model`, `brep` source types or document state.
  RobotStudio composes the same mechanics over `Object`/`Link` domains (`robotstudio.md` 2.9, `F35`); its
  multi-selection interaction and multi-subject panels wait for `RS2`.

### 2.10 A view offers its selection domains through one ability interface (G1, G4, G9, G12, G13)

- **What**: a view that lets a user switch the kind of thing a click selects derives the framework GUI ability
  `gui::SelectionDomains` (the same interface-not-taxonomy rule as `gui::View3D`,
  `../decisions/ADR-2026-11-29-view-abilities-are-interfaces.md`). Its declaration lives in `SelectionDomains.hpp` <!-- drift-ok -->
  in the shared GUI SDK, with its key function (`~SelectionDomains()`) in appfw's gui library:
  - `struct SelectionDomainOption { String id; String label; Icon icon; }`: one offered domain's presentation
    facts. `id` is a non-empty ASCII product-local identity (stable for the view), `label` is the product's
    translated display text, and `icon` is the optional presentation glyph for the mode button/popup entry (null
    means text-only/fallback glyph). The shared status presenter is the icon consumer (`2.11`); like labels, icons
    are presentation and never an identity or lookup key. The struct's layout is part of the cross-plugin ABI
    (54u).
  - `virtual std::span<const SelectionDomainOption> selectionDomains() const = 0`: the view's ordered offered table,
    borrowed and valid for the view's lifetime. Only user-offerable domains are listed; internal enum values
    (BrepStudio's `Vertex`/`Shell` today) stay out until the product chooses to offer them. Offered ids are unique
    within the table.
  - `virtual String activeSelectionDomain() const = 0`: the offered id of the active domain, or an empty string when
    the active domain is an internal unoffered one (the view has no offered match).
  - `virtual bool setActiveSelectionDomain(const String& id) = 0`: applies the domain switch through the product's
    existing typed state (`SelectionDomainState::activate` and group rules). Returns `false` for an empty or unknown
    id and leaves the state unchanged; returns `true` when `id` is offered and is now active (the already-active id
    is a no-op with no event).
  - `Event<SelectionDomains, EventArgs> activeSelectionDomainChanged`: the one active-domain change event, fired
    after the view's active-domain state has been updated whenever it changes from any source - keys, a selection
    click whose `SelectionDomainState` transition switches domains, a view API, the status presenter, a command or
    the view's first scene build. It carries no payload; handlers re-read `activeSelectionDomain()`. The event lives
    on the ability, not duplicated as one per product view.
- **One separate summary ability for the status bar**: a view that has selectable content derives
  `gui::SelectionSummary` (`SelectionSummary.hpp`, key function in appfw's gui library):
  `virtual String selectionSummary() const = 0` returns a product-translated, already-formatted display summary of
  the active selection - a selected occurrence/node name, or a short count-and-noun form such as `3 faces` / `3面`
  whose wording and spacing come from a singular/plural `%1` translation template with no total count - or an empty
  string when nothing is selected / the active domain is unoffered / no document exists. `Event<SelectionSummary,
  EventArgs> selectionSummaryChanged` fires once after any selection, active-domain or content change that changes
  the displayed text; it carries no payload. Selection sets, keys, element identities, counts and highlight state
  stay product-owned - only presentation text crosses this seam (G13). The products compute and cache the summary
  in the view (the single owner of selection); the structure panels no longer compute or display it.
- The product keeps ONE ordered option table for its view; `selectionDomains()` returns it, and the view's keyboard
  mapping reads the same table while the status presenter reads it through the ability. A product view's typed
  state keeps `activeDomain()` / `setActiveDomain(SelectionDomain)`; the ability owns the string-id spellings
  `activeSelectionDomain()` / `setActiveSelectionDomain(const String&)` (the getters cannot share a name with
  different return types). Keys `1`..`N` select the Nth offered option, so table order is also shortcut order.
  BrepStudio's offered table is `part` (`Occurrence`), `face`, `edge`, `body` (labels `Part`, `Face`, `Edge`,
  `Body`, each with its own picker icon); MeshStudio's is `node`, `triangle` (labels `Node`, `Triangle`, each with
  its own picker icon). The active-domain default remains product-owned (BrepStudio chooses `face` after its first
  non-empty display; MeshStudio starts at `node`). MeshStudio's product-specific `activeSelectionDomainChanged`
  signal is retired: the ability event is the one active-domain notification.
- **Why**: `G1` - two products share selection mechanics and previously each exposed its own domain list, combo and
  change signal; an ability with one option table removes the duplicate UI sync and keeps keys and status presentation from
  drifting when an option is added, and one event prevents a second notification for the same fact. `G4` - callers
  address domains by stable id, not enum ordinals from another plugin, and read a span/ids with explicit lifetimes.
  `G9` - a product adds options and derives the ability without changing appfw (RobotStudio later added `object` /
  `link` the same way). `G12` - the ability states what a view offers; the typed enum, sets and highlights stay with the product.
  `G13` - only presentation identity and selection choice cross the seam, no geometry or product content.
- **Boundary**: no selection contents, keys, sets, modes or highlight state cross the interface; no framework
  `SelectionDomain` enum or global state is introduced. The ids are product-local stable identities; labels are
  translated by the product when the option table is built (the interface does not know product translation
  domains). `SelectionDomainOption`'s layout and the ability's vtable/event layout are cross-plugin ABI; the plugin
  ABI bumps when it lands. An object that does not derive the ability has no switchable selection domain; a failed
  cast is that answer. An empty offered table is not a valid implementation: a view derives the ability only when
  it offers at least one option. Like `View3D`, the ability is not gated on activation - a view answers and switches
  its state before or after `activate()`, and calls/events are application (GUI) thread only.

### 2.11 One status presenter mirrors the current view's selection domain; selection stays view state (G1, G2, G4, G14)

- **What**: the shared shell (`app_shell`) owns one `SelectionStatusPresenter`. It registers two `StatusBarItem`s on
  the shell window's `statusBar()`, each with role `StatusBarItemRole::Document` and provider `app_shell`
  (`appfw-status-bar.md` F4-F8), behind a Qt-free `Impl` (Pimpl):
  - `app_shell.statusbar.selection_mode` (right side, title `Selection mode`, overflow priority
    `StatusBarItem::kOverflowPriorityAction`) carries an **icon-only mode button** (22 x 22 px, flat transparent
    chrome until hovered/pressed/open) whose click opens a `QMenu` popup list of the view's offered options (option
    icon, translated label, check mark on the active entry) - never a combo box. The style's menu-indicator arrow and
    menu-button width are suppressed (`image: none`, `width: 0`) so no stray caret appears and the active option's
    icon (or a neutral fallback glyph when the active option has no icon or the active id is empty) stays exactly
    centred. Its tooltip/accessibility name is built from the translated `What a click selects` phrase and the
    active label; option icons/labels appear in the menu;
  - `app_shell.statusbar.selection_summary` (left side, title `Selection info`, overflow priority
    `StatusBarItem::kOverflowPriorityReadout`) carries a **selection-summary label** showing
    `SelectionSummary::selectionSummary()` verbatim as single-line plain text (fixed 22 px height, elided at 280 px
    with the full text in a tooltip), hidden while the summary is empty.
  Each item owns one content `Control` (the `QToolButton` or `QLabel` itself) with no wrapper layout: the framework
  item cell supplies padding and vertical centring. The right-side mode button is a stable action anchored to the
  bar's right edge; the left-side summary is a variable readout beside the progress/message zone, so growing summary
  text or a transient message never moves the button, and width pressure hides the readout before the action.
  The presenter owns both item wrappers and both content wrappers, destroys every item wrapper before its content
  wrapper, and app_shell's unload withdraws both items with `removeItems("app_shell")` before the presenter deletes
  them.
  - The presenter binds the host through `GuiApplication::centralDocumentHost()` and follows
    `CentralDocumentHost::currentViewChanged` (`appfw-document-model.md` 2.15). The event is not replayed: after
    connecting, the presenter reads `currentView()` once and binds that view, so an already-open current document is
    reflected immediately. It probes the view for `SelectionDomains` and `SelectionSummary` independently: no current
    view or neither ability offers both items hidden with `setItemVisible(false)` (both stay registered); a domain
    ability with no options hides only the mode item, and an empty summary hides only the summary item. A floating
    document is still the current view, so each item stays shown as its own content dictates.
  - On every view switch it disconnects the previous view's `SelectionDomains` and `SelectionSummary` subscriptions
    before binding the new view (the `closed` order in `appfw-document-model.md` 2.15 lets it release first),
    repopulates the popup actions from the new view's ordered options, clears the summary, and reads the active id
    and selection summary once immediately rather than waiting for change events. A view's first-build default
    (`face` in BrepStudio) is therefore reflected even though it happens during `activate()`; an empty active id
    (internal unoffered domain) leaves no menu entry checked and shows the fallback mode glyph.
  - A menu action calls the view ability's `setActiveSelectionDomain(id)`. Changes from keys, a selection click or
    programmatic calls arrive through the ability's `activeSelectionDomainChanged` event and update the active icon,
    tooltip and checked menu entry. A refused setter re-mirrors the ability's current id so the menu/button never
    shows a choice the view did not take. `SelectionSummary::selectionSummaryChanged` refreshes the summary label and
    its item visibility.
  - The structure panels have dropped their selection-domain and selected-item readouts: the view's abilities and
    the shared status items are the single presentation of mode and selection state, and the panels only mirror the
    view selection into their tree rows (and keep MeshStudio's size readout). No selection-domain command or CLI
    entry is added now (backlog `appfw-selection.md` T1).
  - The window and document host are borrowed: a `QPointer<QWidget>` guards the native status bar alongside both item
    containers. If the window (with its status bar) is destroyed before the presenter, both containers die with the
    bar and teardown only releases wrappers and inert subscriptions; if an item was removed externally before the
    window dies, its wrapper still owns the container, the native-bar guard clears with the window, and teardown
    never dereferences the destroyed status-bar wrapper.
  - Selection domain and selection summary remain view state: no document, config or persisted "last domain" value is
    written; closing a document drops its view state and the next document starts with its product's default;
    switching between open documents preserves each existing view's active domain. Summary count text uses a
    singular/plural `%1` translation template owned by the product, for example `%1 faces` -> `3 faces` and
    `%1面` -> `3面`; the total count is deliberately not shown.
- **Why**: `G1` - one presenter serves both products and every view implementing the abilities, instead of two
  product status items duplicating document tracking, hide/show and signal rebinding. The mode button is a stable
  action and the summary is a variable readout: they have different zones, lifetimes and overflow roles, so they are
  two items rather than one composite cluster (`ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md`;
  `appfw-status-bar.md` 2.1). The button stays anchored on the right while the summary grows on the left, and
  transient messages never move it. `G2` - appfw owns the ability and status-bar model; app_shell owns the shared
  presenter; products own their domains, selection state, display summary and count-format templates. `G4` - the
  presenter never guesses a product enum or selection; it mirrors the abilities' id/label/icon and summary text.
  `G14` - the active domain lives on the per-document view that owns selection, and the items live on the window that
  presents the solution; neither carries a copy. One presenter follows the current document type (BrepStudio's
  options on a B-rep document, MeshStudio's on a mesh document) rather than two product presenters fighting over
  visibility and load order.
- **Boundary**: the presenter owns no selection state and no domain table; it caches only the current view's event
  connections and hides each item for "no current view / no ability / no content for that item" (the document-scope
  refusal the ribbon expresses with `Hide`) and does not create views. The status items are presentation; their
  mutation is the view interaction state, not a document edit (no undo, dirty flag or history entry). The mode button
  and summary label are independent item contents owned by one presenter/provider; the selection-domain
  command/script entry and a persisted preference remain future items (`../backlog/appfw-selection.md`). Removing
  the panel readouts and the product's dedicated signal, and adding the abilities, change product-private
  UI/headers and bump the plugin ABI for the new cross-plugin interfaces (55u; the currently shared appfw plugin ABI
  is 56u with the status-bar visibility menu and overflow, `appfw-status-bar.md` 9.3). Option labels/icons and count
  templates are built when the view constructs its table (current locale); a runtime language switch is not a
  consumer today (`G8`).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Framework selection vocabulary | `SelectionMode`, `selectionModeFor(bool,bool)` and `selectionModeFor(ModifierKey)` | in place (`Selection.hpp`) |
| F2 | Domain layouts and state machine | `SelectionDomainLayout`, `SelectionDomainState` implement active-domain switching, retention groups and `Remove` purity | in place (`Selection.hpp`, `SelectionTest`) |
| F3 | Deterministic selection sets | `SelectionSet<Key>` sparse sorted-unique and `OrdinalSelectionSet` dense bitset both apply the mode algebra and report actual changes | in place (`Selection.hpp`, `SelectionTest`) |
| F4 | Generic change delta | `SelectionChange<Domain, DomainCount>` with exact active + per-domain bits, mapped by each view to its signals | in place (`Selection.hpp`, product views) |
| F5 | BrepStudio selection migration | `BrepSelection` uses `SelectionMode`, `SelectionSet<OccurrencePath>`, `SelectionSet<PlacedBody>`, `SelectionDomainState`, `SelectionChange`; occurrence, body and element groups; Remove no longer clears/switches | in place (`BrepSelection.hpp`, `BrepSelectionModelTest`) |
| F6 | MeshStudio selection migration | `MeshSelection` uses `SelectionDomain` (`Node`/`Triangle`), `SelectionMode`, `SelectionSet<TriangleRef>`, `SelectionDomainState`, `SelectionChange`; explicit triangle chord; view/panel renamed | in place (`MeshSelection.hpp`, `MeshRenderView.hpp`, `MeshStructurePanel.hpp`, `MeshSelectionTest`) |
| F7 | Shared modifier mapping | Both products' views/panels use `selectionModeFor`; duplicated static helpers removed | in place |
| F8 | Selection-domain view ability | `SelectionDomains` offers ordered options by stable id/label, reads and sets the active id and emits one change event; products implement it with one option table | landed |
| F9 | Shared status presenter | `app_shell` registers a right-side mode action item and a left-side summary readout item from one presenter, follows the current view abilities, mirrors both directions safely and hides each without content | landed |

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
  `MeshSelectionTest.NodeAndTriangleDomainsStayExclusive`,
  `MeshSelectionTest.RemoveIsPureAndTheTriangleChordKeepsTheActiveDomain`.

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

- **Behaviour**: `MeshSelection` owns the `Node` node singleton, the `Triangle` `SelectionSet<TriangleRef>`, the
  active domain and the two-group layout (`Node` and `Triangle` are exclusive); `Remove` is pure, the Node-mode
  triangle chord clears the node selection while keeping Node active, the view exposes its selection summary through
  `SelectionSummary`, and view signals map from generic change bits. MeshStudio is mesh-only: it
  has no face/edge domains, ordinal topology pairing or `Ctrl+A` element selection (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
  With F8/F9 landed, its dedicated `activeSelectionDomainChanged` signal is retired in favour of the ability event and
  its structure panel combo is retired.
- **Constraints** (C1, C2, C7): selection is view state; triangle/node addresses are typed; no global selection.
- **Requirements** (R2, R3, R4, R6, R7): preserve the Ctrl-click chord and content-change clearing.
- **Acceptance** (T4): `MeshSelectionTest.*`, `MeshSceneTest.*`,
  `MeshStudioStructureTest.ThePanelListsTheNodesAndMirrorsSelection`,
  `MeshStudioTest.CtrlClickSelectsATriangleAndTheOverlayDoesNotStealThePick`.

### 3.8 F7 Shared modifier mapping

- **Behaviour**: `BrepRenderView` and `BrepStructurePanel` no longer define `selectionModeFor`; MeshStudio's
  `MeshRenderView` maps `event.modifiers` through `appfw::selectionModeFor`; right/other modifiers fall back to
  Replace as documented.
- **Constraints** (C1, C3): mapping one place.
- **Requirements** (R1): same modifier semantics across views and panels.
- **Acceptance** (T1, T3, T4): mode-mapping unit test and click/panel tests.

### 3.9 F8 Selection-domain and selection-summary view abilities

- **Behaviour**: a product view derives `gui::SelectionDomains`; `selectionDomains()` returns a borrowed span over
  its one ordered option table (`SelectionDomainOption{id, label, icon}`), `activeSelectionDomain()` answers the
  offered active id or an empty string when the active internal domain is unoffered,
  `setActiveSelectionDomain(id)` returns false for empty/unknown ids and applies the product's existing
  `SelectionDomainState` transition otherwise, and the ability's `activeSelectionDomainChanged` event fires after
  the state update whenever the active domain changes regardless of source (including a selection that switches
  domains). BrepStudio offers `part`, `face`, `edge`, `body`; MeshStudio offers `node`, `triangle`; each option
  carries its product picker icon; internal domains not offered are omitted; keys `1`..`N` select the Nth option.
  MeshStudio's duplicate product signal is retired. The same views derive `gui::SelectionSummary`:
  `selectionSummary()` returns the product-translated active selection summary (single selected occurrence/node name,
  or a short count-and-noun form generated from a singular/plural `%1` translation template, for example `3 faces` /
  `3面`, with no total count; empty when nothing is selected or the active domain is unoffered) and
  `selectionSummaryChanged` fires when that displayed text changes; the views compute/cache it so the structure
  panels carry no readout or summary duplication.
- **Constraints** (C9): product locale labels; unique non-empty stable ids; no selection contents/sets/keys cross
  either interface (only the summary text); no framework domain enum; valid option table is non-empty; keys `1`..`N`
  follow the table.
- **Requirements** (R9): one option table per product feeds keys and the presenter through the ability; any
  active-domain change emits the ability event once after state update; any summary change emits the summary event
  once after the state update.
- **Acceptance** (T6): `SelectionDomainsTest.BrepViewOffersOrderedOptionsAndAnnouncesActiveDomain`,
  `SelectionDomainsTest.MeshViewOffersNodeAndTriangleAndUsesTheAbilityEvent`,
  `RobotStudioTest.TheViewOffersObjectAndLinkDomainsAndMirrorsTheSelectionInItsAbilities`, plus the structure-panel/key
  cases (`MeshStudioStructureTest.ThePanelAndKeysSwitchNodeAndTriangleDomains`,
  `BrepStudioTest.StructurePanelShowsTreeSelectionAndHidesElements`).

### 3.10 F9 Shared status presenter

- **Behaviour**: `app_shell` adds two `StatusBarItem`s (role `Document`, provider `app_shell`):
  `app_shell.statusbar.selection_mode` on the right side (title `Selection mode`, overflow priority
  `StatusBarItem::kOverflowPriorityAction`) containing a 22 x 22 px icon-only mode button, and
  `app_shell.statusbar.selection_summary` on the left side (title `Selection info`, overflow priority
  `StatusBarItem::kOverflowPriorityReadout`) containing a plain-text selection-summary label. The button opens a
  popup menu of the offered options (icon + label + checked active entry), not a combo box, and suppresses the
  menu-indicator arrow/menu-button width so its glyph stays centred; the label shows the view's selection summary
  verbatim (elided at 280 px, full text in tooltip). The presenter binds `GuiApplication::centralDocumentHost()`,
  reads `currentView()` once after connecting, follows `CentralDocumentHost::currentViewChanged`, and probes the
  current view for `SelectionDomains` and `SelectionSummary` independently (their Qt widgets/subscriptions live
  behind a Qt-free Pimpl). The mode item is offered when the view offers domain options; the summary item is offered
  when the summary text is non-empty. A summary-only view shows the summary without a mode button; a domains-only
  view shows the mode button without a summary. The presenter repopulates and mirrors both on view switches. A menu
  pick calls the view ability; external domain changes mirror silently; a refused pick re-mirrors the active id;
  summary changes update the label. The structure panels hold tree/visibility (and Mesh size) with no
  selection/domain readout. On app_shell unload both items are withdrawn via `removeItems("app_shell")` before the
  presenter deletes its wrappers; a native-bar guard keeps teardown safe when an item was removed earlier and the
  window is already gone.
- **Constraints** (C9, C10): presenter owns no selection/domain state or summary text; no config persistence; each
  item remains registered while hidden; no document dirtying.
- **Requirements** (R9, R10): open/switch/close, initial current view and floating documents keep the button, menu
  and summary in step; a key/API change updates the button/menu/summary without feeding back a user pick; the right
  mode action stays anchored while the left summary changes or a transient message shows.
- **Acceptance** (T7): `SelectionStatusPresenterTest.FollowsTheCurrentViewAndMirrorsBothDirections`,
  `SelectionStatusPresenterTest.BindsAnAlreadyCurrentViewThroughTheInitialRead`,
  `SelectionStatusPresenterTest.SummaryOnlyViewShowsSelectionStatusWithoutAModeButton`,
  `SelectionStatusPresenterTest.ModeButtonStaysAnchoredWhileSummaryTextChanges`,
  `SelectionStatusPresenterTest.OutlivesItsWindowWithoutTouchingTheDeadStatusBar`,
  `SelectionStatusPresenterTest.DestroyingTheWindowAfterExternalRemovalIsSafe`.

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
| BrepStudio aliases | `SelectionMode = appfw::SelectionMode`, `SelectionChange = appfw::SelectionChange<SelectionDomain,6>`, domain layout, `occurrenceSelectionChanged`/`bodySelectionChanged`/`elementSelectionChanged` | `BrepSelection.hpp` |
| MeshStudio aliases | `SelectionMode = appfw::SelectionMode`, `SelectionChange = appfw::SelectionChange<SelectionDomain,2>`, `hasNodeSelectionChange`/`hasTriangleSelectionChange` | `MeshSelection.hpp`; domains are `Node` and `Triangle` (mesh-only product) |
| RobotStudio types | `SceneSelection` (`Object` set over `const SceneObject*`, `Link` set over `LinkAddress`, exclusive layout, `prune()`, `SelectionChange`), view typed API and `SelectionDomains`/`SelectionSummary` implementations | `SceneSelection.hpp`; view `SceneRenderView`; labels `Object`/`Link`, option ids `object`/`link` |
| `MeshRenderView` selection API | `activeDomain()` / `setActiveDomain(SelectionDomain)`, `selectNode()`, `selectTriangle(entry, triangle, SelectionMode)`, `selectTriangleChord()`, signals `selectionChanged`, `triangleSelectionChanged`; the `SelectionDomains` ability supplies `selectionDomains()` / `activeSelectionDomain()` / `setActiveSelectionDomain(const String&)` / `activeSelectionDomainChanged` | product view adapter over `MeshSelection`; the former product `activeSelectionDomainChanged` signal is retired and the typed accessors use `Domain` to leave the ability's string-id names free |
| `MeshStructurePanel` / `BrepStructurePanel` | tree/visibility view (and Mesh `sizeText()`), no selection-domain or selected-item readout | state presentation lives in the view abilities and the shared status presenter |
| `SelectionDomains` | view ability in `appfw/gui/SelectionDomains.hpp`: `std::span<const SelectionDomainOption> selectionDomains() const`, `String activeSelectionDomain() const` (empty when unoffered/internal), `bool setActiveSelectionDomain(const String& id)`, and `Event<SelectionDomains, EventArgs> activeSelectionDomainChanged` fired after state update | cross-plugin GUI ability with key function in appfw; offered table non-empty and borrowed for view lifetime; no product enum/keys/sets cross; MeshStudio's duplicate signal is retired |
| `SelectionDomainOption` | `{ String id; String label; Icon icon; }`: one offered domain's unique non-empty stable ASCII identity, translated label and optional mode-button/menu icon (null means text-only/fallback glyph) | labels and icons belong to the product presentation and are built with the option table; layout is part of the plugin ABI (54u); the shared status presenter is the icon consumer |
| `SelectionSummary` | view ability in `appfw/gui/SelectionSummary.hpp`: `String selectionSummary() const` (product-translated active selection summary such as a name or `3 faces` / `3面`, or empty when none) and `Event<SelectionSummary, EventArgs> selectionSummaryChanged` fired after the displayed text changes | cross-plugin GUI ability with key function in appfw; presentation text only - no selection sets/keys/ids cross; derived beside `SelectionDomains` by Brep/Mesh/RobotStudio views; plugin ABI 55u |
| `SelectionStatusPresenter` | shared shell presenter (`app_shell` private header/source): registers right-side `app_shell.statusbar.selection_mode` (icon-only mode button with suppressed menu indicator + popup menu, action overflow priority) and left-side `app_shell.statusbar.selection_summary` (plain-text summary label, readout overflow priority) items, binds `GuiApplication::centralDocumentHost()`, reads the current view once, follows `currentViewChanged`, shows/hides each item by its own ability content, forwards option icons/menu state, mirrors active id and summary, calls the ability on user pick, withdraws both by `removeItems("app_shell")` on unload, and guards the native bar against window-first or external-removal teardown | app_shell-private presentation; owns no selection state or summary text; owns two items and two content wrappers; window/native bar borrowed |
| `CentralDocumentHost::currentViewChanged` | `Event<CentralDocumentHost, CurrentViewEventArgs>` carrying the newly synced current view borrowed (`nullptr` when none) after the host's sync; not replayed, so a consumer reads `currentView()` once after connecting | removes subscription-order dependence for view-following surfaces (`appfw-document-model.md` 2.15) |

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
- `C9` A view's offered selection domains are one ordered, non-empty option table behind `SelectionDomains`
  (`std::span<const SelectionDomainOption>` valid for the view's lifetime); the table lists only user-offerable
  domains with unique non-empty stable ASCII ids, labels are translated by the product when the table is built,
  keys `1`..`N` select the Nth option, `activeSelectionDomain()` is empty when the active domain is internal and
  unoffered, and every active-domain change raises the ability event once after state update. No selection contents,
  keys, modes or sets cross the interface. `SelectionSummary` returns only a product-translated display string and
  raises its event once after the displayed text changes; no selection sets, keys or identities cross it.
- `C10` The shared status presenter owns no selection/domain state or summary text; it caches only the current view
  connections, mirrors the current view's abilities through two items - a right-side mode action
  (`kOverflowPriorityAction`) and a left-side summary readout (`kOverflowPriorityReadout`) - offering each through
  its visibility as its own content dictates, writes no config/document, reads the view once after connecting, and
  displays both without feeding a programmatic update back as a user action. The split is required by the two
  status-bar zones and their different lifetimes (`appfw-status-bar.md` 2.1; new ADR); the two items stay owned by
  one presenter/provider and unload together.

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
- `R7` Product-specific behavior (BrepStudio hidden pruning/ElementMap retarget; MeshStudio Node/Triangle domains and
  Node-mode triangle chord) is preserved and tested; MeshStudio has no B-rep element/topology-pairing state
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- `R8` Adding a domain to a product touches its domain enum/layout/storage and typed API only; `appfw` needs no
  change.
- `R9` Each product's keyboard shortcuts read its one ordered option table (the presenter reads it through
  `selectionDomains()`); keys `1`..`N` select the Nth option; `setActiveSelectionDomain()` returns false for
  empty/unknown ids, returns true for the offered id, and the ability event fires once after every actual
  active-domain change from any source (including a selection that switches domains). The view's `selectionSummary()`
  reflects the active selection and fires `selectionSummaryChanged` when the displayed text changes.
- `R10` The status presenter binds the current view from `currentView()` once after connecting and then from
  `CentralDocumentHost::currentViewChanged`: each of the two items is hidden when its own content is absent, shown as
  content dictates for a floating current view, updated across open/switch/close, with user picks forwarded, external
  domain changes mirrored silently (refused pick re-mirrors the active id), the mode button free of a dropdown arrow
  with a centred glyph, and selection-summary changes reflected in the left readout (simple count-and-noun text with
  no total). The right-side mode button stays anchored and unmoved while the left summary changes width or a
  transient message shows, and remains positioned when other items are added, hidden, removed or reordered.

### 5.3 Invariants (N#)

- `N1` A `SelectionDomainLayout` has one group per dense domain value; `groupOf` is a direct indexed lookup.
- `N2` `SelectionDomainState::activate` is a no-op when the target is already active; `prepareSelection` for
  `Remove` is empty; for other modes it clears every non-target group even when target stays active.
- `N3` `clearAll()` clears every selection set and keeps the active domain.
- `N4` A product chord may leave a non-active domain set non-empty (MeshStudio Node-mode triangles); `Remove` on the
  chord does not clear other domains; the next ordinary selection clears other groups.
- `N5` `SelectionSet` never stores duplicate keys and preserves sort order after every mutator; `OrdinalSelectionSet`
  tail bits beyond `size()` stay clear.
- `N6` `SelectionChange::domainChanged(domain)` means the set content actually changed; `activeDomainChanged()`
  means the active value moved; `any()` is their OR.
- `N7` No framework selection registry exists; each view owns its selection state and its state dies with the view.
- `N8` Product view signals for selection content and product facts remain public product API (`selectionChanged`,
  `triangleSelectionChanged`, BrepStudio's selection signals); the active-domain change has one notification, the
  ability's `activeSelectionDomainChanged` event, with no second dedicated product event. The framework's change
  value is internal data.
- `N9` `SelectionDomains::selectionDomains()` returns a borrowed ordered span valid for the view's lifetime;
  `activeSelectionDomain()` names an offered id or is empty when the active domain is internal and unoffered; the
  ability event fires after the state update and handlers re-read the state.
- `N10` The status presenter is a pure mirror: it stores no selection set, no domain preference and no cached
  current id across a view switch, only the current view's connection; each bind reads the view's options and active
  id immediately, and an announcement is not replayed so the initial bind reads `currentView()`.

## 6. Caveats and Traps

### 6.1 P1 Selection state pushed into `graphics`, `models` or the document

- **How it fails**: selection becomes content (dirtying the document, saved in files, invalidating caches) or renderer
  state that cannot represent product identities.
- **How to detect it**: selection fields on `Model`, `Geometry`, `Assembly` or a dirty flag set by a click; a
  framework registry holding current selection.
- **How to prevent it**: keep picking in `graphics`, mechanics in `appfw`, state and typed APIs in product views
  (2.1, C1/C2).

### 6.2 P2 `additive` booleans and `PickKind` return

- **How it fails**: a product cannot express `Remove`; "Node/Face/Edge/Triangle" mixes an interaction mode with an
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

- **How it fails**: after a product chord leaves Triangle non-empty with Node active, selecting a node assumes nothing
  else must be cleared; the stale triangle set later drives a command or highlight.
- **How to detect it**: `prepareSelection` not called on active-domain item selection; chord leaves another group
  set and next normal selection doesn't clear it.
- **How to prevent it**: `prepareSelection()` always clears non-target groups for `Replace`/`Add`/`Toggle` even when
  target is already active; the chord is an explicit product method (N2/N4, `MeshSelectionTest.SelectionModes...`).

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

### 6.7 P7 Product-local status items and duplicate option lists

- **How it fails**: BrepStudio and MeshStudio each add their own status item, own document following and own
  domain list beside their panel combos; the two items fight over visibility, order drift follows plugin load order,
  and adding an offered domain touches the combo, key map and status item separately.
- **How to detect it**: two status mode items showing different option lists at once; a domain added to one
  surface but missing from another; duplicated `DocumentManager::current_changed` handlers resolving views.
- **How to prevent it**: one `SelectionDomains` ability with one ordered option table per product, one shared
  status presenter following the host's current view, and no panel combo (2.10-2.11, F8/F9).

### 6.8 P8 A status presenter binding done as a `DocumentManager::current_changed` subscriber

- **How it fails**: the presenter subscribes to `DocumentManager::current_changed` before the host's handler, or
  connects to `CentralDocumentHost::currentViewChanged` after the host already synced its initial document and
  assumes an event will replay it; in the first case it reads the previous view or no view before the host builds
  the lazily created view, in the second the selection items stay hidden on the first document.
- **How to detect it**: `currentView()` is null inside a `current_changed` handler while the host later shows the
  document; opening the first document leaves the status mode button unpopulated until a selection/domain change.
- **How to prevent it**: follow `CentralDocumentHost::currentViewChanged`, which fires after sync with the view
  resolved, and read `currentView()` once immediately after connecting for the initial state (the event is not
  replayed). Never rely on subscription order for correctness (`appfw-document-model.md` 2.15).

### 6.9 P9 Teardown dereferencing a borrowed status bar

- **How it fails**: the item is withdrawn externally (or the plugin unload order changes), its wrapper now owns the
  container, then the window and status-bar wrapper are destroyed while the presenter still holds the raw
  `StatusBar*`; a destructor that only checks `item_->impl() != nullptr` calls `removeItem()` through a dangling
  wrapper (ASan/heap use-after-free). Checking the item's native container alone catches the window-first case but
  not external removal followed by window destruction.
- **How to detect it**: `SelectionStatusPresenterTest.DestroyingTheWindowAfterExternalRemovalIsSafe` under ASan;
  the raw presenter pointer in `SelectionStatusPresenter.hpp` used without the native guard.
- **How to prevent it**: keep the `QPointer<QWidget>` native-bar guard alive beside the borrowed wrapper and check
  both the guard and the item container before touching the bar in teardown; on unload withdraw by provider first.

### 6.10 P10 Splitting an atomic control group across sibling status items

- **How it fails**: controls that must always travel together as one unit are registered as separate `StatusBarItem`s
  (for example a progress track, its percentage, cancel button, badge and stage message split into five items).
  Placement, visibility, overflow and removal are item-level, so another contributor can be inserted between them,
  the controls can overflow or hide independently, and the user sees a broken half-cluster.
- **How to detect it**: a presenter registers several items for one atomic group; the controls have different
  declared sides or independent offered flags even though one cannot function without the others.
- **How to prevent it**: one atomic control group is ONE `StatusBarItem` whose content is one composite `Control`
  holding every control (`appfw-status-bar.md` 2.3). A right-side stable action and a left-side variable readout are
  NOT an atomic group: they have different zones, lifetimes and overflow roles and must be separate items owned by
  one presenter/provider (`ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md`).
  `SelectionStatusPresenterTest.ModeButtonStaysAnchoredWhileSummaryTextChanges` guards the separate, anchored
  presentation.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Put selection sets/modes/highlight state in `graphics` | Renderer would know product identities/highlights; picking stays a scene query; conflicts with `graphics-scene.md` R1/D2 (`G2`, `G13`) | `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` |
| D2 | Put selection state on `models::Model`, `Geometry` or document/source | A click would dirty/save content and pollute every generic consumer (`G2`, `G13`, `G14`) | `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` |
| D3 | Leave each product to implement mode/domain/sets again | Two products already drifted on `additive`/`PickKind`/`Remove`/modifier mapping; second bug class comes from duplicated rules (`G1`, `G5`, `G6`) | `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` |
| D4 | One type-erased `SelectionView`/`SelectionService` in `appfw` | Loses product-typed addresses, forces dynamic allocation/type checks and a lowest-common-denominator API; no consumer needs runtime polymorphism (`G4`, `G8`, `G10`) | `../decisions/ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` |
| D5 | One generic `SelectionSet<ElementAddress>` for every product | BrepStudio groups placed-body context to avoid repeating occurrence paths; dense ordinal tables need a bitset (`OrdinalSelectionSet`), sparse stable-id keys need a sorted set; storage policy is product cost (`G10`, `G14`) | — |
| D6 | Keep product-local `PickKind`/`additive` aliases alongside new names | Two spellings for one concept drift and hide the migration; pre-release product headers can move cleanly (`G1`, `G6`) | — |
| D7 | Each product contributes its own status-bar switcher and keeps its panel combo | Duplicated document/view following, two items competing for the right zone, and combos/keys that drift from one option list (`G1`, `G5`, `G6`) | `../decisions/ADR-2026-12-27-selection-domain-is-a-view-ability.md` |
| D8 | A framework `SelectionDomain` enum, global selection-domain service or persisted last-domain preference | Domains are product vocabulary with different counts and meanings; a global enum/registry is the type-erased service this page rejects (`G4`, `G8`, `G13`, `G14`) | `../decisions/ADR-2026-12-27-selection-domain-is-a-view-ability.md` |
| D9 | A generic `set_selection_domain` command/CLI entry now | No console/scripting consumer yet, and each product's declared parameter choices differ; the view ability setter is the one mutation path and a command can wrap it later (`G8`) | `../decisions/ADR-2026-12-27-selection-domain-is-a-view-ability.md` |
| D10 | Keep the mode button and summary readout in one composite right-side status item | They have different roles (stable action vs variable readout), so one item cannot put them in the right/left zones or let overflow drop the readout before the action; the action must survive a growing summary or transient message (`G1`, `G14`) | `../decisions/ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md` |
| D11 | Put the summary readout in its own middle status-bar zone | A third zone has no independent subject or lifetime; left variable readouts and a right-anchored action group already keep buttons fixed without adding a zone model (`G1`, `G8`) | `../decisions/ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | Framework mode mapping, domain layout/state machine (activation, retention, Remove purity, same-active clearing), sparse/dense sets and mode algebra are covered without a product/Qt dependency | `tests/test_appfw/SelectionTest.cpp`: `SelectionModeMapsTheStandardModifierChord`, `SelectionSetAppliesEveryModeDeterministically`, `OrdinalSelectionSetKeepsTailBitsClearAndAppliesModes`, `DomainStateRetainsWithinOneGroupAndClearsOtherGroups`; `./build/bin/test_appfw --gtest_filter=SelectionTest.*` |
| T2 | Product views map generic change bits to their signals; highlight/frame updates only on content change | `tests/test_gui/BrepSelectionModelTest.*`, `tests/test_gui/BrepStudioTest.*`, `tests/test_gui/MeshSelectionTest.*`, `tests/test_gui/MeshSceneTest.*`, `tests/test_gui/MeshStudioTest.*`, `tests/test_gui/SceneSelectionTest.*`, `tests/test_gui/RobotStudioTest.*` |
| T3 | BrepStudio selection uses stable owner/address identity, placement/element groups, pure Remove, visibility prune and edit retarget through framework mechanics | `tests/test_gui/BrepSelectionModelTest.cpp` (`OccurrenceSelectionAppliesModesAndClearsElementDomain`, `ElementSelectionModesRetainOtherKindsAndDomainRules`, `RemoveNeverSwitchesDomainsOrClearsRetainedSets`, `ElementStorageIsDeterministicAndRetargetsOnlyEditedBody`, `BodySelectionIsExclusiveAndRemoveIsPure`), `BrepStudioTest.*` |
| T4 | MeshStudio selection uses `SelectionDomain`/`SelectionMode` with Node/Triangle exclusive groups, pure Remove, the triangle chord keeping Node active and deterministic triangle storage | `tests/test_gui/MeshSelectionTest.cpp`, `tests/test_gui/MeshSceneTest.cpp`, `tests/test_gui/MeshStudioStructureTest.cpp` (`ThePanelAndKeysSwitchNodeAndTriangleDomains`), `tests/test_gui/MeshStudioTest.cpp` (`CtrlClickSelectsATriangleAndTheOverlayDoesNotStealThePick`) |
| T5 | Existing product suites and the full filtered GUI selection suites remain green | `test_appfw`, `test_gui` filtered selection suites, `test_brepstudio`, `test_meshstudio` |
| T6 | A view ability exposes the ordered offered options as a borrowed span (each with its product picker icon), returns the offered active id or empty for an internal unoffered domain, refuses empty/unknown ids, changes through the shared domain state and fires one event after state update for any source (including selection-driven switches); the product view exposes its `SelectionSummary` (empty/name/simple count-and-noun forms, no total) and its keys `1`..`N` use the same table; MeshStudio's duplicate signal is gone and the structure panels carry no selection/domain readout | `SelectionDomainsTest.BrepViewOffersOrderedOptionsAndAnnouncesActiveDomain`, `SelectionDomainsTest.MeshViewOffersNodeAndTriangleAndUsesTheAbilityEvent`, `BrepStudioTest.StructurePanelShowsTreeSelectionAndHidesElements`, `BrepStudioTest.MultipleOccurrencesSelectIndependentlyAndPanelReflectsTheSet`, `MeshStudioStructureTest.ThePanelAndKeysSwitchNodeAndTriangleDomains`, `MeshStudioStructureTest.ThePanelListsTheNodesAndMirrorsSelection`, `RobotStudioTest.TheViewOffersObjectAndLinkDomainsAndMirrorsTheSelectionInItsAbilities` |
| T7 | The shared status presenter registers a right-side mode action item (`kOverflowPriorityAction`) and a left-side summary readout item (`kOverflowPriorityReadout`); binds the initial `currentView()` after connecting, follows the current view across open/switch/close/floating, offers/hides each item from its own ability content (including a summary-only view without a mode button), shows an icon-only mode button with no menu-indicator arrow and popup menu (option icons/labels/checked state, no combo box), mirrors domain and summary changes without feedback (refused pick re-mirrors), hides the summary when empty, keeps the mode button anchored on the right while the summary grows or a transient message shows and while other items come and go, withdraws both items by provider on unload, survives a window destroyed first or after external removal, and leaves document/config untouched | `SelectionStatusPresenterTest.FollowsTheCurrentViewAndMirrorsBothDirections`, `SelectionStatusPresenterTest.BindsAnAlreadyCurrentViewThroughTheInitialRead`, `SelectionStatusPresenterTest.SummaryOnlyViewShowsSelectionStatusWithoutAModeButton`, `SelectionStatusPresenterTest.ModeButtonStaysAnchoredWhileSummaryTextChanges`, `SelectionStatusPresenterTest.OutlivesItsWindowWithoutTouchingTheDeadStatusBar`, `SelectionStatusPresenterTest.DestroyingTheWindowAfterExternalRemovalIsSafe` |

## 9. Status and Evolution

### 9.1 Current Status

`src/fw/appfw/sdk/vine/appfw/Selection.hpp` implements `SelectionMode`, modifier mapping, `SelectionChange`,
`SelectionDomainLayout`, `SelectionDomainState`, `SelectionSet` and `OrdinalSelectionSet`. BrepStudio's
`BrepSelection`, MeshStudio's `MeshSelection` and RobotStudio's `SceneSelection` use these mechanics; the
view/panel APIs use consistent `SelectionDomain`/`SelectionMode` vocabulary and shared modifier mapping.
RobotStudio composes its `Object` / `Link` domains through these mechanics and implements the two status abilities;
its multi-selection interaction and multi-subject panels wait for `RS2` (`robotstudio.md` 2.9).
The `SelectionDomains` and `SelectionSummary` abilities and the shared `app_shell` status presenter (F8/F9) are
landed: `appfw/gui/SelectionDomains.hpp` and `SelectionSummary.hpp` (key functions in `appfw`), BrepStudio,
MeshStudio and RobotStudio derive them with one ordered option table each (ids, labels and picker icons) and read
their keys
`1`-`N` from that table, the views compute/cache the selection summary, the structure panels keep only tree/visibility
(and Mesh size) with no selection/domain readout, and `app_shell/SelectionStatusPresenter` binds the host's initial
`currentView()` and `currentViewChanged` with two items - a right-side mode action (icon-only button + popup option
list, no dropdown arrow) and a left-side summary readout - owned by one presenter/provider, plus guarded teardown.
MeshStudio's duplicate product `activeSelectionDomainChanged` signal is gone.
The product views expose their typed active value as `activeDomain()` / `setActiveDomain(SelectionDomain)` so the
ability owns the string-id `activeSelectionDomain()` / `setActiveSelectionDomain(const String&)` names.

### 9.2 Known Gaps and Backlog

- Multi-selection interaction, multi-subject panels and a transform gizmo for RobotStudio wait for `RS2`
  (`robotstudio.md` 2.9; `.ai/backlog/robotstudio.md`); its selection mechanics and `Object`/`Link` domains are
  already shared.
- Box/window selection is a product query/gesture over the shared selection mechanics (`graphics-interaction.md`;
  MeshStudio's implementation is `meshstudio-box-selection.md`); hover preselection remains an open product/picking
  query (`BS7` for BrepStudio), not a framework selection state.
- B-rep selection/display lives in BrepStudio over its source addresses; there is no second B-rep product viewer to
  extract a shared abstraction for (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- A selection-domain command/CLI entry and a persisted per-user domain preference wait for their triggers in
  `../backlog/appfw-selection.md`.

### 9.3 Compatibility and Migration

- `appfw/Selection.hpp` is additive and header-only; no plugin ABI bump is needed for the inline/template types.
- Product plugin headers are pre-release plugin-private code: MeshStudio renamed `PickKind`→`SelectionDomain`,
  `activePickKind`→its typed domain accessors (now `activeDomain()`/`setActiveDomain(SelectionDomain)` after the
  ability's string-id names arrived), `activePickKindChanged`→the `SelectionDomains` ability event (the interim
  product signal was retired), `setPickKind`→`setSelectionDomain` (later retired with the combo),
  `pickKindText`→`selectionDomainText`, and `bool additive` parameters were replaced by `SelectionMode`; tests and
  docs moved with them. BrepStudio's `SelectionMode` is now an alias of `vn::appfw::SelectionMode` and its
  `SelectionChange` is the framework template alias; `SelectionChange` fields were replaced by per-domain queries
  and helpers.
- Behavior change: `BrepSelection::selectElement(Remove)` and other product `Remove` operations are pure deletions (no
  active switch, no cross-group clear); BrepStudio adds `SelectionDomain::Body` (value 5) as its own exclusive group
  and grows `SelectionChange` to 6 domains, with body rows selecting placed bodies; `SelectionSet` enumerates keys in
  sorted order; MeshStudio's triangle/node selection uses the full `SelectionMode` chord mapping (Shift adds, Ctrl
  toggles, Ctrl+Shift removes) while plain click still replaces and the Node-mode Ctrl triangle chord still keeps
  Node active. MeshStudio's B-rep element domains and topology pairing were removed with its B-rep support
  (`ADR-2026-12-27-meshstudio-is-mesh-only.md`).
- `graphics::Picker` gained the additive `pickRegion()` query and result types for MeshStudio's box selection
  (`meshstudio-box-selection.md`); its ray/line queries are unchanged. `models::Model`, `brep` source types and
  document/undo contracts are unchanged.
- Landed migration (F8/F9, plugin ABI 53u): both product views derive `SelectionDomains` with their one ordered
  option table and fire the ability event after every active-domain change; product typed getters/setters are
  renamed `activeDomain()` / `setActiveDomain(SelectionDomain)` to leave the ability's string-id names free;
  MeshStudio retires its duplicate `activeSelectionDomainChanged` signal and its listeners use the ability event;
  the structure panels drop their selection-domain combo (and, in 55u, their remaining selection/domain readouts);
  `app_shell` registers the right-side mode action and left-side summary readout items, binds the host's initial
  `currentView()` once and withdraws both on unload; the cross-plugin GUI interfaces live in
  `SelectionDomains.hpp` / `SelectionSummary.hpp`
  beside `View3D.hpp` with their key functions in appfw's gui library; and the presenter uses the registered
  `StatusBarItem` API (`appfw-status-bar.md` 9.3).
- Plugin ABI 54u adds the optional `Icon` field to `SelectionDomainOption` (the status presenter/menu's icon
  consumer); plugin ABI 55u adds the `SelectionSummary` ability (key function in appfw, new cross-plugin
  vtable/event) and the product views' implementations. Every plugin that builds/reads the option table or the
  summary ability is rebuilt. The presenter's two separate items (left summary label, right mode button/menu) are
  presentation-only with no public ABI; its teardown guard is internal. The `StatusBarItem` overflow priority presets
  are header constants and do not change the plugin ABI.
- The structure panels drop their selection-domain/selected-item readout widgets and getters (`selectedText()` /
  `selectionDomainText()`); product code and tests read `SelectionDomains` / `SelectionSummary` on the view instead.
  The presenter replaces its `RibbonComboBox` content with a right-side action item holding an icon-only mode
  button + `QMenu` popup (no dropdown indicator) and a left-side readout item holding the summary label, and the
  product count summaries use simple
  `%1` templates with no total; its private header/source signatures change, not the plugin ABI.

## 10. References

### 10.1 Code

- Framework mechanics: `src/fw/appfw/sdk/vine/appfw/Selection.hpp`, tests `tests/test_appfw/SelectionTest.cpp`.
- View abilities and shared status presenter: `src/fw/appfw/sdk/vine/appfw/gui/SelectionDomains.hpp`,
  `src/fw/appfw/sdk/vine/appfw/gui/SelectionSummary.hpp`,
  `src/plugins/app_shell/src/SelectionStatusPresenter.hpp`, `src/plugins/app_shell/src/SelectionStatusPresenter.cpp`,
  `tests/test_gui/SelectionStatusPresenterTest.cpp`.
- BrepStudio selection: `src/apps/brepstudio/plugins/brepstudio/src/BrepSelection.hpp`,
  `BrepRenderView.hpp`, `BrepStructurePanel.hpp`; tests `tests/test_gui/BrepSelectionModelTest.cpp`,
  `tests/test_gui/BrepStudioTest.cpp`.
- MeshStudio selection: `src/apps/meshstudio/plugins/meshstudio/src/MeshSelection.hpp`,
  `MeshRenderView.hpp`, `MeshStructurePanel.hpp`, `MeshScene.hpp`; tests `tests/test_gui/MeshSelectionTest.cpp`,
  `tests/test_gui/MeshSceneTest.cpp`, `tests/test_gui/MeshStudioStructureTest.cpp`.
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
- `../decisions/ADR-2026-12-27-selection-domain-is-a-view-ability.md`,
  `../decisions/ADR-2026-11-29-view-abilities-are-interfaces.md`,
  `../decisions/ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md`.
- `appfw-status-bar.md` 2.2-2.6 (the registered item model the presenter uses),
  `appfw-document-model.md` 2.15 (the current-view announcement).
- `../backlog/appfw-selection.md` (open command/preference triggers).

### 10.3 External Sources

- Blender/FreeCAD/Unity/Unreal selection sets and edit-mode selection domains as industry references: selection is a
  product domain concept with explicit selectable element kinds, set operations and mode modifiers; renderers expose
  picking/ID queries only.
- Standard desktop selection semantics: plain click replace, Shift add, Ctrl toggle, Ctrl+Shift remove, empty click
  clears active selection.
- AutoCAD's right-side status-bar tools are mostly global drafting toggles, while SolidWorks/Onshape selection
  filters and Blender's element modes are per-view/per-context facts; this page follows the latter for the selection
  domain (a mirror of view state) and leaves global tool toggles to the status-bar backlog.
