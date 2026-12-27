# ADR-2026-12-27: Status-bar actions and readouts are separate zone items

- Status: accepted and implemented (design in `../design/appfw-status-bar.md` 2.1-2.3/2.12 and
  `../design/appfw-selection.md` 2.11)
- Date: 2026-12-27
- Related: `../design/appfw-status-bar.md`, `../design/appfw-selection.md`,
  `../decisions/ADR-2026-12-27-status-bar-items-are-registered-placement-nodes.md`,
  `../decisions/ADR-2026-12-27-status-bar-user-visibility-and-overflow.md`,
  `../decisions/ADR-2026-12-27-selection-domain-is-a-view-ability.md`

## Background

The selection mode button and the selection summary were first two status items on opposite sides, then merged
into one composite right-side item so the pair could not be separated by other contributions. In use that merge
conflated two different subjects:

- The mode button is a stable action control: the user expects it in the right-hand group of fixed buttons, at a
  fixed position that does not move while text changes or transient messages appear.
- The selection summary is a variable readout: its width changes with the selection, it may disappear while empty,
  and it should yield before fixed controls when the window narrows. The left progress cluster also carries a
  variable stage message, so the bar already has a variable/status region.

A single composite item cannot express different zone, overflow priority and visibility lifetimes for those two
controls. It also makes the summary's visibility control the button's visibility and leaves no place for a future
right-side action group without moving the summary along with it.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep one composite right-side selection item | Atomic placement/visibility/withdrawal for the pair | Forces the variable readout into the stable action zone; summary width/hide and button width/hide are coupled; future right-side buttons cannot form a clean group; ignores different lifetimes (`G1`, `G14`) |
| B. Two zones; split selection mode action and summary readout into two items, with named overflow priority presets (chosen) | Right action stays anchored and survives messages/width pressure; left readout stays variable and yields first; one presenter/provider still owns and withdraws both; no new zone or public ABI break (`G1`, `G4`, `G14`) | Two item wrappers and contents to manage; visibility menu lists two entries unless chosen otherwise; callers use the priority presets explicitly |
| C. Add a third middle status-bar zone for variable messages | Visually explicit center region | A middle region has no independent owner or lifetime; duplicates the left variable zone, changes `StatusBarSide`, placement, overflow and menu grouping, and adds a Qt layout model for no new capability (`G1`, `G8`) |
| D. Split the two items but leave all overflow priorities at the default | Simplest split | Equal priority tie-breaks by logical order, so left variable readouts can be kept while right action buttons are hidden; fails the stable-button requirement (`G4`, `G10`) |

## Decision

Choose **B**:

1. Keep the two existing zones, divided by content lifetime and role, not by screen position:
   - `Left` is the variable/status zone: normal widgets beside the transient message area, containing variable
     readouts (progress cluster, selection summary) that `showMessage()` may temporarily replace.
   - `Right` is the stable/action zone: permanent widgets anchored to the right edge, containing fixed action
     controls and indicators. A variable-width item that must outlast messages may be ordered leftmost in the right
     group; its growth extends leftward and never moves fixed items to its right. No third middle zone is added.
2. `StatusBarItem` exposes two header-only overflow priority presets:
   - `kOverflowPriorityAction = 100` for stable action controls;
   - `kOverflowPriorityReadout = -100` for passive variable readouts;
   - the default 0 remains neutral (for example the progress cluster).
   The existing whole-item overflow ranks by priority descending then logical order ascending, so narrow bars drop
   readouts first, then neutral items, while action controls stay. Content width caps remain content-owned
   (selection summary 280 px, progress stage 260 px).
3. `SelectionStatusPresenter` registers two items from one presenter, both role `Document`, provider `app_shell`:
   - `app_shell.statusbar.selection_mode` on the right (title `Selection mode`, `kOverflowPriorityAction`) with the
     icon-only mode button content and popup menu;
   - `app_shell.statusbar.selection_summary` on the left (title `Selection info`, `kOverflowPriorityReadout`) with
     the plain summary label content.
   Each item is offered independently from its own content (options exist / summary non-empty). The presenter owns
   both item and content wrappers, destroys every item wrapper before its content wrapper, and provider withdrawal
   removes both. The right button stays anchored while the summary text changes or a transient message shows.
4. A group of controls that must always move, hide and withdraw atomically stays one item with composite content
   (for example the progress cluster). Controls with different zone, lifetime or overflow roles are separate items,
   even when one presenter owns them for the same feature.
5. No plugin ABI bump: the split is app_shell-private presentation and the priority presets are header constants.

## Consequences

- Good: the right-side action group stays stable under summary growth, transient messages and width pressure;
  variable readouts follow the left-zone rules and yield before actions.
- Good: the selection presenter still owns the whole feature and withdraws both items by one provider; each item's
  visibility reflects its own content instead of conflating empty summary with absent mode options.
- Good: future right-side action buttons have an explicit survival tier (`kOverflowPriorityAction`) and a clear zone
  convention without changing the status-bar model.
- Bad / cost: two items and two contents need teardown and visibility handling; the right-click visibility menu lists
  the mode action and summary readout separately (both carry translated titles). A caller that omits the presets
  falls back to neutral priority 0 and may lose a right button before a left readout.
- Trigger (when to reopen): a real consumer needs a persistent message region with its own owner, visibility and
  overflow policy that cannot be expressed as a left readout item or a leading right-zone item.

## Evidence

- Design: `../design/appfw-status-bar.md` 2.1, 2.2, 2.3, 2.12, P2, P8, D11-D12;
  `../design/appfw-selection.md` 2.11, F9, C10, R10, P10, T7, D10-D11.
- Acceptance: `SelectionStatusPresenterTest.FollowsTheCurrentViewAndMirrorsBothDirections`,
  `SelectionStatusPresenterTest.SummaryOnlyViewShowsSelectionStatusWithoutAModeButton`,
  `SelectionStatusPresenterTest.ModeButtonStaysAnchoredWhileSummaryTextChanges`,
  `GuiTest.StatusBar_HidesLowestPriorityItemsWhenWidthRunsOutAndRestoresThem`.
