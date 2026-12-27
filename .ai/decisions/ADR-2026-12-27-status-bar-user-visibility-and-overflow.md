# ADR-2026-12-27: Status bar user visibility and width-aware overflow

- Status: accepted and implemented (design in `../design/appfw-status-bar.md`; `F7`-`F8` landed in plugin ABI 56u)
- Date: 2026-12-27
- Related: `../design/appfw-status-bar.md`, `../design/appfw-selection.md`, `../backlog/appfw-status-bar.md`,
  `../decisions/ADR-2026-12-27-status-bar-items-are-registered-placement-nodes.md`

## Background

The registered status-bar model (`StatusBarItem` with id/role/side/provider and placement) exposed programmatic
visibility only. A status bar shared by the framework and plugins needs the two user-facing behaviours a desktop
status bar has (VS Code and AutoCAD are the ordinary reference points):

- right-clicking the bar or an item must list the contributed items and let the user show or hide each one without
  restarting or losing its registration;
- when the window is too narrow for every offered item, the bar must hide whole items instead of squeezing every item
  until none is readable, and bring them back when room returns.

Two design traps surfaced while specifying this:

- A single visibility boolean cannot serve both the producer ("this item has content right now") and the user ("I
  want this item"); the selection presenter hides its item when the current view has no selection content, and its
  next `setItemVisible(true)` would silently undo a user's hide choice.
- A single generic maximum width on `StatusBarItem` would clip a content widget without telling the content how to
  elide or what tooltip holds the full text. Existing variable-width labels already own their bounds (selection
  summary 280 px, progress stage 260 px).

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Reuse `setItemVisible()` as the user visibility choice | No new state or API | Producer updates overwrite user hide/show; empty presenters would be forced visible or the user preference lost (`G1`, `G4`) |
| B. Separate offered / user-visible / overflow-hidden state with one effective visibility query; context menu toggles the user flag; bar overflow hides whole items by explicit priority (chosen) | Producer, user and layout each own one fact; menu is purely a view of the user flag; narrow layouts stay readable and deterministic; item content keeps its own elision (`G1`, `G4`, `G10`, `G14`) | Three internal flags instead of one; two new metadata fields (`title`, `overflowPriority`) and two public user-visibility calls; plugin ABI bump |
| C. Put a generic per-item maximum width on `StatusBarItem` | One cap for every item | A container-level cap clips content with no ellipsis or full-text tooltip, and the content already knows what text is bounded; a second mechanism fights content layout (`G1`, `G7`) |
| D. Let QStatusBar squeeze items, or clip the bar | Least code | Items shrink below their natural width and clip text/controls; the bar can impose a minimum window width or overlap (`G4`, `G11`) |
| E. Persist user visibility and add a dedicated overflow drawer now | Closest to a mature IDE feature set | No product or user has asked for persistence or a drawer yet; configuration belongs to a later consumer (`G8`, backlog `T1`/`T2`) |

## Decision

Choose **B**:

1. `StatusBarItem` gains two metadata fields read when the item is added: `title()` (the producer-translated label
   shown in the visibility menu; an empty title or empty id omits the item from the menu) and
   `overflowPriority()` (higher survives longer when the bar lacks room, default 0; it is not placement order).
2. `StatusBar` keeps three independent visibility facts per entry: `offered` (`setItemVisible()`), `user_visible`
   (`setItemUserVisible()`, default true) and the computed `overflow_hidden`. Effective visibility is
   `offered && user_visible && !overflow_hidden`, and `isItemVisible()` returns that effective answer. Removal drops
   all three states; a re-added item starts offered and user-visible. `isItemUserVisible()` answers the user choice
   alone.
3. Right-clicking the bar or any item opens an on-demand `QMenu` listing every offered item that has both an id and a
   title, in logical order with a separator between the left and right blocks. Each checkable action reflects
   `user_visible`; triggering it only calls `setItemUserVisible()` and never changes registration, order or the
   producer's offered flag. With no listable item no menu opens. No persistence and no user reordering are added.
4. The bar never squeezes items. Only offered, user-visible items compete for the available width. Candidates are
   considered by descending `overflowPriority`, then ascending logical order; an item is kept whole when its natural
   width fits the remaining budget, otherwise it is hidden (including a single item wider than the bar). Hidden items
   stay registered, offered and user-visible, preserve logical order, and reappear when resizing or content changes
   make room. Recompute runs on add/remove/visibility changes, bar resize/show and content layout requests; menu open
   state is unaffected by overflow.
5. No generic per-item maximum width is added. Item content owns its own width cap, elision and tooltip for expanding
   text (selection summary 280 px, progress stage 260 px); the bar handles the total budget by hiding whole items.
6. Framework items set titles (`Progress`, `Selection`); the progress and selection presenters otherwise keep their
   existing content/layout contracts. Plugin ABI moves to 56u because `StatusBar`/`StatusBarItem` layouts and
   vtables grew.

## Consequences

- Good: a presenter's own availability updates and the user's hide/show choice cannot overwrite each other; the
  selection cluster can disappear with no view and still honor a user who hid it earlier.
- Good: narrow windows hide complete items by a stated, testable rule instead of squeezing labels or forcing a
  larger window minimum; the right-click menu lists the same registered logical order.
- Good: item content keeps control of wording, elision and full-text tooltips; no generic clipping layer hides text
  without recovery.
- Bad / cost: an item without an id or title is not reachable from the visibility menu (programmatic visibility still
  works); producers must translate and set a title to opt into user control. User visibility resets on removal and
  does not survive restarts until the persistence trigger fires. Space-hidden items have no dedicated overflow
  drawer; they return with width and are still listed (checked) in the visibility menu while overflowed.
- Trigger (when to reopen): a product needs visibility to survive restarts (`../backlog/appfw-status-bar.md` T1); or a
  product needs direct access to space-hidden items at a fixed narrow width (T2).

## Evidence

- Design: `../design/appfw-status-bar.md` 2.2, 2.6, 2.11-2.12, F4, F6-F8, C1, C9, C12-C14, R10-R11, P4, P9-P10,
  D3-D4, D7-D10.
- Acceptance: `GuiTest.StatusBar_ContextMenuTogglesUserVisibilityIndependentlyOfOwner`,
  `GuiTest.StatusBar_HidesLowestPriorityItemsWhenWidthRunsOutAndRestoresThem`.
- Precedent: `../design/appfw-status-bar.md` 2.6 (visibility separate from registration), `appfw-selection.md` 2.11
  (producer-driven hide/show of the selection cluster).

> **Correction (2026-12-27, separate zone items)**: the selection status is now two items - the right-side mode
> action (`app_shell.statusbar.selection_mode`, `kOverflowPriorityAction`) and the left-side summary readout
> (`app_shell.statusbar.selection_summary`, `kOverflowPriorityReadout`); producer availability, user visibility and
> overflow apply to each item independently and the split follows
> `ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md`.
