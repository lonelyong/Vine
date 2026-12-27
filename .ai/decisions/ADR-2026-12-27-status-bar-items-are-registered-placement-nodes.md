# ADR-2026-12-27: Status bar items are registered placement nodes

- Status: accepted and implemented (design in `../design/appfw-status-bar.md`; `F4`-`F6` landed in plugin ABI 53u)
- Date: 2026-12-27
- Related: `../design/appfw-status-bar.md`, `../design/appfw-selection.md`, `../design/appfw-ribbon.md`,
  `../design/appfw-backstage.md`, `../design/apps-product-template.md`,
  `../backlog/appfw-status-bar.md`

## Background

The status bar was redesigned once into two zones with borrowed `Control` items (`addItem(Control*, StatusBarSide)`),
`Control::name()` as the key and add order as the only order (`appfw-status-bar.md` 9.1). That is enough for the
framework's progress cluster, but it is not a contribution surface:

- the first shared non-framework consumer is the right-side selection-domain switcher, which must declare a semantic
  role, a stable id, a provider and a side, survive document open/switch/close and withdraw on plugin unload;
- AutoCAD-style status bars carry several independent tools; add order alone cannot anchor a plugin item around a
  semantic slot without depending on load order, and `Control::name()` is not a contribution identity;
- there is no bar-level visibility separate from removal and no provider-based withdrawal, so a plugin with several
  items must own and remember every removal;
- the ribbon and Backstage already solved the same class of problem with id/role/placement/provider/visibility; the
  status bar was the inconsistent surface.

The earlier design rejected a `StatusBarItem` type because there was no consumer for a third ordering rule
(`G8`). That trigger has now arrived: the selection presenter and future shell/product tools need identity, role,
placement and provider withdrawal.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep raw `Control*` + side + add order | Smallest change; no new public type | No semantic anchor, no explicit id distinct from `Control::name()`, no bar-level visibility or provider withdrawal; every new contributor duplicates lifecycle and ordering drifts with plugin load order (`G1`, `G4`, `G5`, `G9`) |
| B. Registered `StatusBarItem` with id/role/side/provider + placement resolution, reusing the ribbon/Backstage pattern (chosen) | One contribution model for all status surfaces; stable lookup, role/id placement, visibility and provider withdrawal; framework progress and presenters share the same road | New public wrapper type and placement/status vocabulary; appfw plugin ABI bump; existing raw callers migrate (`G1`, `G4`, `G9`, `G11`) |
| C. Numeric priority ordering only | Simple single integer | Cannot express "before/after a role or id"; inserting a standard item renumbers every priority and load order leaks back (`G4`, `G9`) |
| D. Full user-customisable layout, persistence and overflow menu now | Matches desktop CAD status bars | No consumer for user customisation or overflow yet; a layout/persistence model would be designed without a real user requirement (`G8`) |
| E. Expose native `QStatusBar` APIs or `StatusBarItem` factory around Qt widgets | Direct Qt control | Qt types/ownership become the contract; two roads onto the framework's own surface (`G2`, `G4`, `G7`) |

## Decision

Choose **B**:

1. `StatusBarItem` is a `Control` container with one borrowed content `Control` (the `BackstagePage::setBody()` body
   rule at add level: `setContent()` clears the content wrapper's owns-native flag, refuses null/no-native, and hands
   a replaced content back to its wrapper; content is caller-owned and installed in at most one item). An item
   declares `id` (ASCII, unique when non-empty; empty is not addressable), `role` (`StatusBarItemRole`: `None`,
   `Activity`, `Document`, `UserRole`; numeric values stable ABI, custom roles `UserRole + n`), `side`
   (`StatusBarSide::Left|Right`, fixed at add) and `provider` (contributor id) before
   `StatusBar::addItem(item, placement)`; an item with no content is refused with `MissingContent`.
2. `StatusBarPlacement` reuses `PlacementWhere` with `append()`, `before/after(id)` and `before/after(role)`.
   Anchors resolve only against items already registered on the same side (id exact; role first in current logical
   order); `append()` puts a role-less item at the side end and a role-bearing item before the first role-bearing item
   with a greater role value (role-less items skipped and never moved; ties keep registration order). A missing
   anchor falls back to the item's `append()` position with `PlacedByFallback`; duplicate non-empty id, invalid anchor
   and missing content add nothing with their status; adding the same object twice returns `AlreadyAdded` with its
   existing logical index; every refusal logs once and nothing throws for a layout refusal. Resolved positions stay
   fixed when other items are removed; no terminal/pinned policy and no numeric priority field are added yet.
3. The bar keeps one logical order (left block then right block, each resolved order) as truth and mirrors it into
   Qt's widgets by side. `addItem()` clears the item wrapper's owns-native flag; `setItemVisible()`/`isItemVisible()`
   separate visibility from registration (visible by default; hidden items stay registered, queryable and anchorable
   but leave the native layout); `removeItem()` returns the native container hidden and unparented and restores the
   wrapper's ownership; `removeItems(provider)` withdraws a contributor's items (hidden included) and returns the
   count. `findItem(id)`, `findItem(role)`, `numItems()` and `itemAt()` read the same logical list, including hidden
   items.
4. The framework progress cluster registers through the same road (`appfw.statusbar.progress`, role `Activity`, side
   `Left`, provider `appfw`), its presenter installed as item content; `GuiApplication` owns the item and presenter
   wrappers and releases them after the bar no longer holds the entry, while `progressPresenter()` stays borrowed.
   Its layout and accessor stay unchanged.
5. User visibility/reordering persistence, overflow/grouping and command-backed toggle items remain trigger-gated
   backlog items; the bar is presentation only and introduces no command vocabulary.

## Consequences

- Good: one registration/query/management vocabulary for the progress cluster, the selection-domain presenter and
  future status tools; placement no longer depends on plugin load order; plugin unload can withdraw by provider;
  hidden items keep their identity and order.
- Good: the status bar matches the ribbon/Backstage contribution pattern, so the product template gains one clear
  contribution row and one id convention (`<product>.statusbar.<name>`).
- Bad / cost: the raw `Control*` overloads are replaced and callers/tests migrate; `Control::name()` stops naming a
  status item; a new cross-plugin wrapper/placement ABI is introduced (appfw plugin ABI bump) and `StatusBarSide`
  moves to `Gui.hpp` beside the role vocabulary. An item is a container around content, so both wrapper lifetimes
  follow the `BackstagePage` body rule and must be documented and tested; `addItem()` now throws on a null item and
  refuses an item without content with `MissingContent`.
- Bad / cost: roles are a framework vocabulary; adding a named role is an ABI addition only when a consumer exists.
- Trigger (when to reopen): user-customisable status bar (persisted show/hide/reorder) or overflow/grouping is asked
  for (`../backlog/appfw-status-bar.md` T1/T2); a contributor needs a fixed-edge item (T4); or two status tools need
  command-bound state (T3).

## Evidence

- Design: `../design/appfw-status-bar.md` 2.1-2.10, F4-F6, 4.1-4.3, C1-C11, R1-R9, N1-N9, P1-P7.
- Precedent: `../design/appfw-ribbon.md` 2.1-2.6, `../design/appfw-backstage.md` visibility/provider/body rules.
- Consumer: `../design/appfw-selection.md` 2.11 (one right-side selection-domain item following the current view).
- Acceptance: `GuiTest.StatusBar_*` item cases (`appfw-status-bar.md` T1-T7).

> **Correction (2026-12-27, presentation)**: the first shared consumer is two registered items from one `app_shell`
> presenter: the left-side selection-summary readout (`app_shell.statusbar.selection_summary`) and the right-side
> mode button (`app_shell.statusbar.selection_mode`); the placement/ownership model above is unchanged
> (`../design/appfw-selection.md` 2.11).


> **Correction (2026-12-27, one-unit cluster)**: superseding the two-item presentation note above, the selection
> cluster is one left-side `StatusBarItem` (`app_shell.statusbar.selection`) whose composite content holds the mode
> button and summary readout together. One user-facing cluster is one item so placement, visibility, add/remove and
> provider withdrawal stay atomic (`../design/appfw-status-bar.md` 2.3/P8; `../design/appfw-selection.md` 2.11/P10).

> **Correction (2026-12-27, right-side placement)**: the one-unit selection cluster sits in the right zone
> (`StatusBarSide::Right`) with the summary label to the left of the icon-only mode button
> (`../design/appfw-selection.md` 2.11). Presentation only; no ABI change.

> **Correction (2026-12-27, separate zone items)**: superseding the one-unit/right-side presentation correction
> above, the selection status is two registered items from one presenter - right-side `Selection mode` action item
> (`app_shell.statusbar.selection_mode`, `kOverflowPriorityAction`) and left-side `Selection info` summary readout
> item (`app_shell.statusbar.selection_summary`, `kOverflowPriorityReadout`) - withdrawn by provider `app_shell`.
> The item registration/placement/ownership model is unchanged; the action/readout zone policy is
> `ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md`.
