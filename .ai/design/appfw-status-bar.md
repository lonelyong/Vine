# The status bar: two item zones, borrowed items, and the progress cluster

> **Status**: living
> **Last verified**: 2026-12-05
> **Scope**: the window's status bar as a framework surface - what an item is, which side it occupies, who owns it,
> how it is removed, and the framework's own progress cluster as the first item. It does not cover what a product
> draws inside its own item, the progress registry (`appfw-progress.md`), or transient message wording.
> **Sources**: `sdk/vine/appfw/gui/StatusBar.hpp`, `src/gui/StatusBar.cpp`, `src/gui/ProgressPresenter.cpp`,
> `src/gui/GuiApplication.cpp`, `tests/test_gui/test_gui.cpp` (`GuiTest.StatusBar_*`,
> `ProgressPresenterTest.*`).
> **Backlog**: `../backlog/appfw-ribbon.md`

## 1. Overview

### 1.1 Problem and background

`gui::StatusBar` was a `QStatusBar` wrapper with one method, `showMessage()` - and it did not even pass the timeout
through. The framework's progress presenter was not an item at all: `GuiApplication` reached into the native
`QStatusBar` and called `addPermanentWidget()`, so the framework had two roads to the same bar (the wrapper and Qt)
and a product had none. The bar itself was the platform default: a dotted size grip in a frameless window, a
full-height progress widget with a hard-coded English cancel button, and the stage text pushed to the far side of
the bar it described.

### 1.2 Goals

- One framework road onto the bar: add a `Control` as an item, on one of two sides, by name.
- A stated ownership and removal contract, so a plugin can take its item back on unload.
- The framework's progress cluster becomes an ordinary item, not a special case.
- The cluster reads message first, bar second; the bar's own text is the percentage alone.
- One flat, palette-driven look that survives the light/dark switch.

### 1.3 Non-goals

- No priority, anchor or per-item ordering beyond add order (`G8`: no consumer for a third ordering rule).
- No provider-based bulk removal: a product that adds items removes them itself (`removeItem()`).
- No status-bar command vocabulary: an item is presentation; a mutating surface must be a command
  (`appfw-command-manager.md` 2.3).
- No per-theme stylesheet: the colours are palette roles plus one neutral translucent grey.

### 1.4 Conclusion in one sentence

**The status bar is two ordered zones of borrowed `Control` items - left for status text beside the message area,
right for permanent indicators - and the framework's progress cluster is simply the first left-side item, whose
bar precedes its message.**

## 2. Design Points

### 2.1 Two zones, placed by side and add order (G1, G4, G9)

- What: `StatusBarSide::Left` items are appended after the transient message area; `StatusBarSide::Right` items are
  appended as permanent widgets, which Qt lays out from the right edge inward. Within a side the add order is the
  order. `numItems()` / `itemAt()` read one logical order: the left block first, then the right block.
- Why: a side plus add order is the whole placement vocabulary a status bar needs; the ribbon's anchors and roles
  answer a harder question (tabs that plugins insert relative to each other) and would be `G8` complexity here. One
  logical order is what lets a caller walk the bar without knowing which side an item chose.
- Boundary: moving an item is `removeItem()` then `addItem()`; there is no in-place reorder, and no third zone.

### 2.2 The bar borrows an item; the native widget is the bar's (G4, G10)

- What: `addItem()` hands the item's native widget to the bar (`addWidget()` / `addPermanentWidget()` reparent it),
  and the bar destroys it with itself. The WRAPPER stays the caller's: it releases itself when its native widget is
  destroyed (the UIElement ownership model). `removeItem()` takes the item out, hides the native widget, unparents
  it and returns the wrapper to the caller, who then owns the widget again and may delete the wrapper.
- Why: one owner per fact. The bar owns the widget (Qt's parent-child lifetime), the wrapper follows its widget, and
  the caller keeps the wrapper - the same rule `DockPanel` and `ProgressPresenter` already follow. A plugin's
  `unload()` owes `removeItem()` for each item it added; without it the wrapper outlives the plugin's knowledge of
  the widget.
- Boundary: the bar never deletes a wrapper, and `removeItem()` never deletes a widget. A caller that deletes a
  wrapper while its widget is still added has broken the rule: the bar keeps an entry whose item died.

### 2.3 The progress cluster is an item, not a special case (G1, G7)

- What: `GuiApplication` creates a `ProgressPresenter` and adds it with `addItem(presenter, StatusBarSide::Left)`;
  the presenter variable in the application data block stays the same borrowed pointer, and app_shell's
  `tasksRequested` seam is unchanged. `GuiApplication::progressPresenter()` therefore returns an item of the bar, not
  a widget injected around the wrapper.
- Why: the framework should not keep a second, Qt-level way onto its own surface; a product cannot be told to use
  `addItem()` while the framework itself uses `addPermanentWidget()`. One road is also what makes the cluster
  removable, hideable and test-drivable like any other item.
- Boundary: the cluster's content and timing remain the progress page's (`appfw-progress.md` 2.6); this page owns
  only where it sits and how it reads.

### 2.4 The cluster reads bar, cancel, badge, message (G3, G11)

- What: left to right: a slim bar (110 px wide, 16 px tall - a status readout, not a dialog progress bar), the cancel
  control (a flat `×` with the translated `Cancel` tooltip and accessible name), the background badge, then the stage
  label (the live stage, or the task title when no stage is named; the breadcrumb while a nested chain is deeper than
  one), elided to 260 px with the full text as its tooltip. The bar's own text is `%p%` only - the message is never
  repeated inside it.
- After a stop request the `×` becomes disabled and the message reads the translated "Cancelling…" until the host
  unwinds (the stage stays in the tooltip); a host waiting for the user is absent from the presentation reads, which
  hides the bar and the cancel control instead of offering a cancellation that cannot reach a prompt.
- Why: only the message changes width, so it sits AFTER every control and nothing moves when a stage name grows or
  shrinks - a cancel button that shifts under the pointer is a defect, not a layout detail. Controls first also keeps
  them beside the bar they act on; eliding bounds the cluster instead of letting one long file name stretch it across
  the status bar. The cancel control is a glyph, not a word: `×` is the close affordance the tab strip and the config
  window already use, it is language-neutral (the English "Cancel" was the widest text in the cluster) and its size
  never depends on a translation. `G11`: one glance tells how far and what.
- Boundary: the order is the presenter's, not the bar's; an item may arrange its own content freely.

### 2.5 One flat look from palette roles (G6, G12)

- What: the bar draws a hairline top separator (`rgba(127,127,127,60)`, which reads on light and dark) and disables
  the size grip (a frameless window has no corner to pair it with). The cluster uses a thin rounded track, a
  `palette(highlight)` chunk, borderless hover-tinted buttons, and the translated `Cancel` label.
- Why: `G6` - the status bar is chrome, so it should look like the rest of the chrome and follow the theme, without
  a stylesheet per theme. The neutral translucent grey is the same rule the Backstage uses because
  `palette(midlight)` is white in the default light palette.
- Boundary: colours that come from a role stay roles; only the separator and the hover tints are literal greys,
  because no palette role answers them.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Items on two sides | `addItem(item, side)`, `removeItem`, `findItem(name)`, `numItems`/`itemAt` | landed |
| F2 | The progress cluster is an item | `GuiApplication` adds the presenter on the left; the badge seam is unchanged | landed |
| F3 | The cluster's reading order and look | bar, cancel, badge, message (elided); flat palette styling | landed |

### 3.2 F1 Items on two sides

- **Behaviour**: `addItem()` appends to the chosen side; a non-empty `Control::name()` is the item id and must be
  unique; adding the same object twice is refused. `removeItem()` drops the record and hands the widget back hidden
  and unparented. `itemAt()` walks left block then right block.
- **Constraints**: `C1`, `C2`.
- **Requirements**: `R1`, `R2`.
- **Acceptance**: `T1`.
- **Caveats**: `P1`, `P2`.

### 3.3 F2 The progress cluster is an item

- **Behaviour**: the presenter is added by `GuiApplication` with `StatusBarSide::Left`; `progressPresenter()` keeps
  returning the borrowed presenter for the shell's `tasksRequested` connection.
- **Constraints**: `C3`.
- **Requirements**: `R3`.
- **Acceptance**: `T2`.
- **Caveats**: `P1`.

### 3.4 F3 The cluster's reading order and look

- **Behaviour**: the bar comes first (110 px wide, no text while indeterminate), then the flat `×` cancel control,
  the badge and the elided stage label; the bar's format is `%p%`; the bar has no size grip and a hairline top
  separator. Bar and message appear and disappear together, and a cluster kept up only for the badge or the hide delay
  shows neither (`appfw-progress.md` 2.6).
- **Constraints**: `C4`.
- **Requirements**: `R4`.
- **Acceptance**: `T3`.
- **Caveats**: `P3`.

## 4. Public Interface

| Interface | Contract | Notes |
|---|---|---|
| `StatusBarSide` | `Left` / `Right`, `std::uint8_t` | the side is fixed at add time |
| `StatusBar::addItem(Control*, StatusBarSide)` | appends; false for null/detached/duplicate | the bar takes the native widget |
| `StatusBar::removeItem(Control*)` | drops the record; widget hidden and unparented; false when absent | the caller still owns the wrapper |
| `StatusBar::findItem(name)` | by `Control::name()`; an empty name never matches | the id vocabulary is the UIElement name |
| `StatusBar::numItems()` / `itemAt(index)` | left block then right block, add order | one logical order |
| `StatusBar::showMessage(msg, timeout_ms)` | transient left message; timeout passed to Qt | 0 keeps it until the next message |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` An item is a `Control`; the bar adds, removes and finds it by wrapper identity and by its non-empty name.
- `C2` The bar owns the native widget of an added item and never the wrapper; `removeItem()` is the only way back.
- `C3` The framework adds its progress cluster through `addItem()`, not through a native `QStatusBar` call.
- `C4` The cluster's order is bar, cancel, badge, message; the bar's text is the percentage alone, the bar stays a
  status readout (about 110 px), the cancel control is a fixed-size `×` (the translated label lives in its tooltip),
  and the message is the only element that may resize (elided to 260 px).

### 5.2 Requirements (R#)

- `R1` Ordering within a side is add order, and `itemAt()` reports the left block before the right block.
- `R2` A duplicate object or a taken id is refused and nothing is added.
- `R3` `GuiApplication::progressPresenter()` still answers the added presenter, or nullptr when the window is absent.
- `R4` The stage label shows the live stage, else the task title; a nested chain reads as a breadcrumb.

### 5.3 Invariants (N#)

- `N1` The bar holds no ownership of wrappers: destroying the bar destroys only native widgets.
- `N2` The framework has one road onto the bar: `addItem()` / `removeItem()`.

## 6. Caveats and Traps

### 6.1 P1 A wrapper deleted while its item is added

- **How it fails**: the wrapper's destructor destroys the native widget (it still owns it), and the bar keeps an
  entry pointing at the dead wrapper; a later `findItem()`/`itemAt()` reads freed memory.
- **How to detect it**: delete a wrapper whose widget is parented into a live bar and then call `numItems()` /
  `findItem()`.
- **How to prevent it**: `removeItem()` first, then delete the wrapper (that is the order the tests use); a plugin
  unloads by removing every item it added.

### 6.2 P2 Transient messages and left items share one side

- **How it fails**: `showMessage()` draws its text in the same zone the left items occupy, and Qt hides the normal
  (left) widgets while a temporary message shows - so a message replaces the progress cluster for its duration
  instead of sitting beside it.
- **How to detect it**: call `showMessage()` while a foreground operation runs; the cluster disappears until the
  message times out.
- **How to prevent it**: keep transient messages short (`showMessage()` with a timeout) and put persistent
  readouts that must outlast a message on the right (`StatusBarSide::Right`); the progress cluster sits on the left
  because its own bar, badge and cancel already say what is running.

### 6.3 P3 A product item that fixes its own height

- **How it fails**: a status bar row is as tall as its tallest child; an item with a large fixed height (a full-size
  button) makes the whole bar taller and the progress cluster look off-centre.
- **How to detect it**: add a `QPushButton` item and compare the bar's height with and without it.
- **How to prevent it**: keep item heights at the bar's own (18 px in the progress cluster's bar) and let the layout
  centre them; the bar imposes no height of its own.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Keep `QStatusBar::addPermanentWidget()` as the public way onto the bar | Qt types and Qt ownership would be the contract, the framework would keep a second road onto its own surface, and the wrapper's lifetime would be the caller's guess (`G2`, `G4`, `G7`) | — |
| D2 | A `StatusBarItem` type with priority, anchors and roles | no consumer for a third ordering rule; side plus add order already answers placement, and a new type would wrap a `Control` to say nothing more (`G8`) | — |
| D3 | A hand-written stylesheet per theme | two colour tables to keep in step with the system theme, and the palette already names every colour used (`G6`, `G10`) | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | Items sit by side in add order, the name is the id, duplicates are refused, removal hands the widget back | `GuiTest.StatusBar_PlacesItemsBySideAndHandsThemBack` |
| T2 | The application hosts the progress presenter as a left-side item and the accessor answers it | `ProgressPresenterTest.*` (the presenter is constructed and driven; `GuiApplication` adds it in `createWindows()`, exercised by every GUI suite) |
| T3 | The bar precedes the controls and the message; a change of message length does not move the cancel button; the bar's text is the percentage alone | `ProgressPresenterTest.PutsTheStageAfterTheBar`; the existing presenter cases (`ShowsBarForActiveHostAndHidesAfter`, `CancelButtonRequestsStop`, `BackgroundBadgeReportsItsActivation`) stay green |

## 9. Status and Evolution

### 9.1 Current status

Landed 2026-12-05: two zones with borrowed items, the framework's progress cluster moved onto `addItem()` (left
side), the cluster laid out (bar, cancel, badge, message) and restyled, and `showMessage()` now honours its timeout.
The size grip is disabled and the bar draws a hairline separator.

### 9.2 Known gaps and backlog

- No bulk removal by provider: a product removes its items one by one. A consumer with several items per plugin
  would justify the same provider vocabulary the Backstage uses (`G8` before adding it).
- No layout persistence: the bar has no user-reorderable items, so there is nothing to persist.

### 9.3 Compatibility and migration

`StatusBar` gained members; nothing was removed. `showMessage()` keeps its signature and now passes the timeout to
Qt. `ProgressPresenter` keeps its type and accessor; its layout and default styling changed, which is presentation,
not API. No framework type moved between modules.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/gui/StatusBar.hpp`
- `src/fw/appfw/src/gui/StatusBar.cpp`
- `src/fw/appfw/src/gui/ProgressPresenter.cpp`
- `src/fw/appfw/src/gui/GuiApplication.cpp`
- `tests/test_gui/test_gui.cpp`

### 10.2 Docs

- `appfw-progress.md` (the registry and the presenters)
- `appfw-ribbon.md` (the placement vocabulary this page deliberately does not repeat)
- `appfw-backstage.md` (the same neutral-grey rule for separators and hover fills)
