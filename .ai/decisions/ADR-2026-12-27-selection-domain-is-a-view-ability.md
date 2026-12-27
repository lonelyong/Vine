# ADR-2026-12-27: A selection domain is a view ability, and one status presenter mirrors it

- Status: accepted and implemented (design in `../design/appfw-selection.md` 2.10-2.11 and
  `../design/appfw-document-model.md` 2.15; landed in plugin ABI 53u)
- Date: 2026-12-27
- Related: `../design/appfw-selection.md`, `../design/appfw-status-bar.md`,
  `../design/appfw-document-model.md`, `../design/brepstudio.md`,
  `../design/meshstudio.md`, `../design/meshstudio-editing.md`,
  `../backlog/appfw-selection.md`, `ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md`,
  `ADR-2026-11-29-view-abilities-are-interfaces.md`

## Background

Selection mechanics are already shared in `appfw/Selection.hpp` (`SelectionMode`, modifier mapping,
`SelectionDomainLayout`/`SelectionDomainState`, deterministic sets, `SelectionChange`), and BrepStudio and
MeshStudio both compose them. What is not shared is the surface that exposes the selection **domain** - what a click
selects:

- BrepStudio's `SelectionDomain { Occurrence, Vertex, Edge, Face, Shell, Body }` and MeshStudio's
  `SelectionDomain { Node, Triangle }` are product vocabulary and must stay that way: they have different counts and
  meanings (`Occurrence/Body/Face/Edge` vs `Node/Triangle`); a framework enum or type-erased service would be a
  lowest-common-denominator type that duplicates the rejected `SelectionView` (`G1`, `G4`, `G8`, `G13`).
- Both products currently carry their own structure-panel `QComboBox`, their own key switch and their own view
  signal; BrepStudio does not even have a dedicated active-domain change signal (`selectionChanged` fires for every
  selection content change). Adding a status-bar switcher per product would copy document following, view rebinding,
  hide/show and mirror-write handling twice, and would leave two right-side items competing for visibility and load
  order.
- The user-facing goal is an AutoCAD/SolidWorks-style right-side status tool that switches the selectable kind
  for the current document and updates across open/close/switch. The active domain is **per-document view state**,
  not a global application preference: each open document keeps its own view and its own active domain, and switching
  away/back preserves it; closing releases it.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Each product contributes its own status-bar item and keeps its panel combo | No framework interface; product controls its whole presentation | Duplicated lifecycle/sync code in two products; two items fight over right-zone visibility/order; panel/keys/status options drift (`G1`, `G5`, `G6`) |
| B. One `gui::SelectionDomains` view ability + one shared shell status presenter (chosen) | One option table per product; one presenter serves every product/view; framework stays free of product enums; follows `View3D` ability precedent | Cross-plugin GUI interface and appfw plugin ABI bump; products implement the interface and retire their panel combo; public types added |
| C. Framework `SelectionDomain` enum or global selection-domain service | Framework can list/switch without an interface | Product semantics differ; type-erased service reintroduces the rejected `SelectionView`; global state violates view-state placement (`G4`, `G8`, `G13`, `G14`) |
| D. Persist a global "last selection domain" preference | New documents start where the user left off | Selection is view state; a saved preference is a second, false owner and diverges per document type (`G14`); backlog trigger only |
| E. Add a generic `set_selection_domain` command/CLI entry now | Scriptable and bindable to command items | No console/script consumer today; each product's offered choices differ, so a shared declaration is awkward (`G8`); backlog trigger |

## Decision

Choose **B**:

1. **The view ability.** `appfw/gui` declares a cross-plugin interface `gui::SelectionDomains` in
   `SelectionDomains.hpp` (key function in appfw's gui library, as `View3D` does; plugin ABI bump):
   `SelectionDomainOption { String id; String label; }` (an icon is not carried today; no product offers one),
   `std::span<const SelectionDomainOption> selectionDomains() const` (ordered offered table, borrowed for the view's
   lifetime, non-empty, unique non-empty ASCII ids), `String activeSelectionDomain() const` (offered id, or empty
   when the active domain is internal/unoffered), `bool setActiveSelectionDomain(const String& id)` (false for
   empty/unknown; true for an offered id including the already-active no-op) and
   `Event<SelectionDomains, EventArgs> activeSelectionDomainChanged`, the one active-domain event, fired after the
   state update for any active-domain change from any source. Product views keep their typed value as
   `activeDomain()` / `setActiveDomain(SelectionDomain)` so the ability owns the string-id names. Labels are translated by the product when the table is
   built; internal domains (`Vertex`, `Shell`) are omitted until offered. The typed `SelectionDomain` enum, sets,
   layouts, keys and highlight stay product-owned; no selection content crosses the ability.
2. **One option table per product.** BrepStudio's view offers `part` (`Occurrence`), `face`, `edge`, `body` (UI labels
   `Part`, `Face`, `Edge`, `Body`); MeshStudio's offers `node`, `triangle` (labels `Node`, `Triangle`). The view's
   `1`..`N` keyboard shortcuts, structure readout and status presenter read the same table. Default domains stay
   product-owned (BrepStudio selects `face` after its first non-empty display; MeshStudio starts at `node`) and are
   reported through the ability. MeshStudio's product-local `activeSelectionDomainChanged` signal is retired so the
   fact has one notification.
3. **One presenter.** `app_shell` owns one `SelectionStatusPresenter` that registers one right-side `StatusBarItem`
   (`app_shell.statusbar.selection`, role `Document`, provider `app_shell`) whose content is the mirror-safe value
   picker (`RibbonComboBox`). It binds `GuiApplication::centralDocumentHost()`, reads `currentView()` once after
   connecting (the event is not replayed), follows `CentralDocumentHost::currentViewChanged`, casts the view to
   `SelectionDomains`, hides via `setItemVisible(false)` when there is no document/view/ability/options (a floating
   current document stays shown) and shows it again on the next bind, repopulates options and reads the active id
   immediately on every rebind, disconnects the previous view before binding the new one, calls
   `setActiveSelectionDomain(id)` on a user pick (re-mirroring on refusal) and mirrors external changes silently; it
   writes no config or document state. On unload it withdraws via `removeItems("app_shell")` before deleting its
   item and picker wrappers.
4. **One host seam.** `CentralDocumentHost::currentViewChanged` (`Event<CentralDocumentHost, CurrentViewEventArgs>`,
   carrying the borrowed view or null) fires once after its sync resolves/creates and activates the current view and
   assigns its own `current_view`; the constructor's initial sync emits no event, and closing the current document
   announces null before `closed` destroys the view. It replaces relying on subscription order relative to the
   host's `DocumentManager::current_changed` handler, and the no-replay rule plus the presenter's initial
   `currentView()` read covers a presenter built after the host.
5. **Product cleanup.** The structure panels drop their selection-domain combos and keep the readout; keyboard
   shortcuts become view shortcuts reading the option table. No selection-domain command/CLI entry is added now.

## Consequences

- Good: one status control serves both document types and future products that derive the ability; options/keys/
  readout cannot drift because they read one product table; status-item order/visibility/provider is governed by the
  registered status-bar model.
- Good: selection stays view state; open/switch/close/floating behavior is derived from the current view and the host
  announcement; no global domain registry or persisted preference is introduced.
- Good: the presenter cannot feed its own mirror write back as a user pick (the picker event is user-only), and a
  failed cast cleanly hides the item for views without selectable domains; a view built after the host still
  reflects the current document through the initial `currentView()` read.
- Bad / cost: a new cross-plugin GUI ABI (`SelectionDomains`, `SelectionDomainOption`, the event) and its plugin ABI
  bump; BrepStudio/MeshStudio views implement the interface, MeshStudio retires its duplicate active-domain signal,
  and their structure panels lose their combo (tests/docs move to the presenter/readout); the status bar item type
  itself arrives with `appfw-status-bar.md` F4-F6. The option table labels are fixed when the view builds the table;
  a runtime locale switch would need a future change notification (`G8`).
- Bad / cost: the direct view-ability mutation is a deliberate exception to "a mutating surface must be a command":
  this is view interaction state (like click/key selection), not a document edit, has no undo/history/dirty effect.
  If a command/CLI entry is needed later it wraps the same ability call (backlog `appfw-selection.md` T1) rather than
  adding a second state route.
- Trigger (when to reopen): a console/script requires switching selection domains (backlog T1); a user requires a
  remembered default domain (backlog T2); a view needs a selection domain that is not representable by one ordered
  option table (for example conditional domains), or a second presenter needs the ability outside the status bar.

## Evidence

- Design: `../design/appfw-selection.md` 2.10-2.11, F8-F9, 4, C9-C10, R9-R10, N9-N10, P7-P9, D7-D9;
  `../design/appfw-document-model.md` 2.15, F11; `../design/appfw-status-bar.md` 2.2-2.6;
  `../design/brepstudio.md` 2.4; `../design/meshstudio.md` 2.12-2.13.
- Precedent: `ADR-2026-11-29-view-abilities-are-interfaces.md`, `ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md`.
- Acceptance: `SelectionDomainsTest.*`, `SelectionStatusPresenterTest.*`,
  `DocumentViewTest.CurrentViewChangeIsAnnouncedAfterTheViewIsSynced`.
- Industry reference: SolidWorks/Onshape selection-filter surfaces and Blender's per-editor element-mode selector
  treat the selected element kind as per-view context; AutoCAD's status-bar tools are mostly global drafting toggles
  and are not the storage model for this per-view domain.

> **Correction (2026-12-27)**: `SelectionDomainOption` now carries an optional presentation `Icon` (`icon`) so the
> shared status picker can show each product's domain glyph; this is a cross-plugin layout change in plugin ABI 54u
> (`../design/appfw-selection.md` 2.10/4.2). The decision, ability interface and ownership boundary above are
> unchanged; the icon is presentation only, like the label, and never an identity or lookup key.

> **Correction (2026-12-27, ABI 55u)**: the shared status presenter now shows an icon-only mode button with a popup
> option list (not a combo box) and the current selection summary supplied by the separate view ability
> `gui::SelectionSummary` (`../design/appfw-selection.md` 2.10-2.11/4.2). The structure panels drop their selection
> and domain readouts; selection state lives in the view abilities and the status bar. The new cross-plugin ability
> and event bump the plugin ABI to 55u; `SelectionDomains` and product ownership are unchanged.

> **Correction (2026-12-27, presentation)**: the selection status is now two registered items from the one presenter:
> the left-side selection-summary readout and the right-side icon-only mode button. The mode button suppresses the
> style's menu-indicator arrow so its icon stays centred, and the summary uses a product-owned singular/plural `%1`
> template that omits the total count (for example `3 faces` / `3面`)
> (`../design/appfw-selection.md` 2.10-2.11). Presentation only; no ABI change.


> **Correction (2026-12-27, one-unit cluster)**: superseding the split-item presentation note above, the selection
> presentation is ONE left-side `StatusBarItem` (`app_shell.statusbar.selection`) whose composite content holds the
> icon-only mode button and the summary readout together (`../design/appfw-selection.md` 2.11). Placement,
> visibility, add/remove and withdrawal are item-level; splitting a cluster across sibling items is rejected
> (`../design/appfw-status-bar.md` 2.3/P8). Presentation only; no ABI change.

> **Correction (2026-12-27, right-side placement)**: the one-unit selection cluster sits in the right zone
> (`StatusBarSide::Right`) with the summary label to the left of the icon-only mode button
> (`../design/appfw-selection.md` 2.11). Presentation only; no ABI change.

> **Correction (2026-12-27, separate zone items)**: superseding the one-unit/right-side presentation corrections
> above, the selection presentation is again two items from one presenter: the right-side
> `app_shell.statusbar.selection_mode` action (`kOverflowPriorityAction`, icon-only mode button) and the left-side
> `app_shell.statusbar.selection_summary` readout (`kOverflowPriorityReadout`, summary label), withdrawn together by
> provider `app_shell`. The action/readout and two-zone rules are in
> `ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md`; presentation only, no ABI change.
