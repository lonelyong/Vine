# Dock panels: a place that hides, not a window that dies

> **Status**: living
> **Last verified**: 2026-12-28
> **Scope**: the framework's dock-panel vocabulary - how a panel is placed, what its states are, what closing one
> does, how a hidden one comes back and how a surface follows it. It does not cover a product's choice of panels or
> their content (`robotstudio.md`, `meshstudio.md`), the ribbon that hosts the toggles (`appfw-ribbon.md`), or layout
> persistence (not built).
> **Sources**: `sdk/vine/appfw/gui/DockPanel.hpp`, `sdk/vine/appfw/gui/DockPanelManager.hpp`,
> `sdk/vine/appfw/gui/DockPanelToggles.hpp`, `src/gui/DockPanel.cpp`, `src/gui/DockPanelManager.cpp`,
> `src/gui/DockPlacement.cpp`, `tests/test_gui/test_gui.cpp` (`GuiTest.DockPanel*`, `GuiTest.DockPanelToggles*`).
> **Backlog**: `../backlog/appfw-ribbon.md` (saved layouts), `../backlog/robotstudio.md` (`RS9`).

## 1. Overview

### 1.1 Problem and background

A panel is a place in the window, but the wrapper behaved like a window that could be thrown away.

- **A docked panel was created floating first.** `addPanel()` asked the docking library for a `dockFloat` pane and
  docked it afterwards. The library's tab group adopts only the pane's CLIENT widget, so the pane container - a
  top-level tool window - was never taken into the layout: a window with six panels started as six small floating
  boxes over the picture, and stayed that way.
- **Closing a panel lost it.** The close button hid the pane, nothing announced it, and nothing could bring it back: a
  panel closed once was gone until the next start.
- **"Is this panel showing?" had no answer.** `Control::isVisible()` is the widget's answer, and for a tab child that
  is wrong (its container is hidden while its page is on screen), so a surface that wanted a checkbox per panel had
  nothing honest to read.

### 1.2 Goals

- One placement rule: a panel is created where it docks, and a second panel on a side joins that side's tab group.
- Closing a panel hides it: identity, content and side survive, so it can come back in place.
- One vocabulary for the pane's state that the window and a UI can both read and follow.
- One way back: a toggle per panel that is checked while the panel is on screen.

### 1.3 Non-goals

- No layout persistence (`saveLayout()` / `applyLayout()`): nothing writes or restores a pane layout yet (`G8`).
- No per-panel icon or group vocabulary: a panel's title is its label, and the side is its group.
- No change to what a product's panel SHOWS: the panels follow the document exactly as before
  (`robotstudio.md` 2.10).
- No new state beyond the library's five: docked, tabbed, floating, auto-hidden, hidden.

### 1.4 Conclusion in one sentence

**A dock panel is a place: it is created at its side, it joins that side's tab group, closing it collapses it and keeps
everything it owns, and `expand()` - driven by a toggle that follows the pane - puts it back where it was.**

## 2. Design Points

### 2.1 A pane is created where it docks, never floated first (G1, G7, G10)

- What: `addPanel()` decides the position (the side, or `dockTab` when that side already has a pane) and the
  neighbour BEFORE the pane exists, then asks the library for a pane at that position. A pane that arrives already
  attached is docked, not recreated.
- Why: the float-then-dock round trip left a real top-level window per panel (see 1.1). The library's tab container
  takes the client widget only, so the container - the floating window - stayed outside the dock tree for the life of
  the process. One decision, made once, is also what a reader expects: nothing is ever floating unless someone floats
  it.
- Boundary: the manager still decides nothing about a panel's STATE after registration; `DockPanel` owns collapse,
  pin, float and expand.

### 2.2 A side holds one tab group (G1, G6)

- What: `dockPlacementFor()` answers where a pane goes on a side as one `DockPlacement` - the position AND the
  neighbour, because
  the library takes both and they are not independent (a tab position without a neighbour is ignored, a neighbour with
  a side docks beside it instead of tabbing into it). The neighbour is the first pane that is on that side IN THE LIVE
  TREE, expressed as the tab GROUP that holds it when it is one. `dockIntoGroup()` is that slot plus the dock call and
  the show, and the add path, `expand()` and `setFloating(false)` all use it.
- Why: it is the library's own requirement - a tab neighbour that is a group member would build a second group and drop
  the original tabs - and it is the rule the add path and the restore path have to share, or the two would disagree the
  moment one learns a case the other does not.
- Boundary: the grouping key is the LIVE side (`dockPositionOf()`), not a remembered copy: a pane the user dragged to
  another side joins the group where it IS, and no second answer can go stale. A product that wants two groups on one
  side is stating a different design; nothing here forbids it later, but nothing builds it today.

### 2.3 Closing hides; the panel keeps identity, content and side (G1, G4, G14)

- What: the close button runs `DockPanel::onClosing()` (a subclass may still veto) and then `collapse()`: the pane is
  taken out of the dock tree, remembers its side and is hidden. The wrapper, its id and its content survive.
  `DockPanelManager::removePanel()` remains the one path that destroys a panel, and it asks the same question once,
  whatever the panel's state.
- Why: an editor's X means "I do not want to look at this now", not "delete my panel". Destroys would also have to
  rebuild a pane (and re-subscribe the document) every time, whereas hiding costs a state change.
- Boundary: the library's own close is refused after the panel has handled it, because the panel owns the decision.
  That makes the installed callback a REQUEST handler rather than "the panel's close", which is what 2.7 states.

### 2.4 A hidden panel returns to its side's group, not to a new split (G3, G6)

- What: `expand()` docks a hidden pane through `dockIntoGroup()` for its remembered side - as a tab of that side's
  group, or on its own when the side is empty - which also shows it, skipping a tab child (whose container must stay
  hidden: showing it would pop a top-level window).
- Why: restoring six panels one by one must rebuild the tab group they started in. Docking each back "to the right"
  would stack six narrow splits, which is a different window than the one the user closed.
- Boundary: `expand()` is a no-op unless the pane is hidden, and it never changes the remembered side.

### 2.5 Presence is one value the window can ask for and follow (G1, G4, G11)

- What: `DockPanel::state()` answers the panel's presence once (`Detached`, `Collapsed`, `Docked`, `Tabbed`,
  `Floating`, `Pinned`), and `isDocked()` / `isTabbed()` / `isCollapsed()` / `isPinned()` / `isFloating()` are its
  cases - one line each over the same value. `isOnScreen()` is the derived question: docked, tabbed or floating, while
  a pinned pane is represented by its strip button. `onScreenChanged` fires from every transition the wrapper
  performs: collapse, expand, pin, unpin, float, and the close button. `dockArea()` reads the live dock tree while the
  pane is in it, and the recorded home side while it is not.
- Why: the library's five states used to be reachable only through four inch-deep booleans, with no spelled answer for
  "docked", so a reader had to hold the library's enum in their head and a missing query had nowhere to go. One value,
  one definition, and the booleans are conveniences over it rather than parallel answers. `Control::isVisible()` cannot
  stand in for any of it: a tab child's container is hidden while its page shows.
- Boundary: the state is the panel's, not the library's - `Hidden` is spelled `Collapsed`, because that is what the
  panel still has. A drag inside the dock tree changes no state this wrapper owns, so it announces nothing; a caller
  that needs that reads the pane's geometry, not this event.

### 2.6 The way back is a toggle, and it follows the pane (G7, G12)

- What: `DockPanelToggles` adds one checkable button per panel to a ribbon group: checked = `isOnScreen()`, a click is
  `DockPanel::toggleOnScreen()` (collapse when showing, expand when collapsed, unpin when auto-hidden); the button
  subscribes to `onScreenChanged`, so a panel closed by its own X unchecks itself. Its label is the panel's title and
  its picture the panel's icon (`DockPanel::setIcon()`), so the panel states what names it and no caller pairs panels
  with icons in a table of its own (`G1`, `G12`); a panel that states no icon leaves the button without one.
- Why: hiding without a way back is a trap, and a toggle that is only set at build time is a stale checkbox - the two
  halves of "close hides" belong in one object so a product adds panels and gets the round trip. The three answers are
  the PANEL's rule, not the ribbon's: a menu item or a shortcut that shows a panel calls the same function, so the
  rule cannot be stated twice.
- Boundary: the group, its buttons and their labels are the product's surface (`robotstudio.md` 2.26); this object only
  wires them and keeps the subscriptions, and the checkbox has one owner - the subscription, not the click handler.

### 2.7 A command is not a close request (G1, G10)

- What: the handler installed on the pane answers a REQUEST. Every framework command that drives a library path which
  may consult it - `collapse()`, and `setFloating(true)` (the library's `floatPane()` closes a tab member first) -
  removes the handler for its duration (`MutedCloseRequest`) and puts it back afterwards.
- Why: the library asks the handler on two paths, and only one is the user pressing X. The other is a tab group letting
  a member go, which our own commands also travel: collapsing a tab member asked it to close, and dragging one out into
  a window asked it too - then collapsed the panel and announced "hidden" before the pane floated. A product with a
  save prompt on close (backlog `RS9`) would have been prompted by a drag. The old answer was a flag around
  `collapse()`, which covered one of the two paths and none the library may grow (`G1`: two answers to "is this a
  close?").
- Boundary: the panel never asks its own `onClosing()` directly - a request arrives only through the library. The
  manager's removal asks it explicitly (2.3), because it destroys rather than hides and must ask for every state.

### 2.8 What the panel states is what the pane shows (G1, G4, G14)

- What: the state a host sets before registration - title, id, features - is pushed to the pane when it arrives
  (`attach()`), and a content replaced afterwards reaches the PAGE the window shows: a tab member's page is swapped
  through its group (`DockingPaneTabbedContainer::replaceClientWidget()`), not by repointing the container the window
  does not display.
- Why: both used to disagree with the pane. `features` was write-only - set before `addPanel()` it never reached the
  pane - so a panel declared `DockFeatures::None` still drew an X; and `setContent()` on a tab member put the new widget
  into the container while the tab stayed on the old page, which was then deleted. One answer per fact (`G1`).
- Boundary: `DockFeatures::All` (closable) is the default, the same default the pane has, so a panel that says nothing
  keeps its X and `None` really means no close button (it can then only be hidden by code). `content()` answers what the
  pane shows, never something the pane refused. And this SDK installs no docking-library header, so `DockPanel.hpp`
  names none: the close-request hook is declared there by name only and defined in the private
  `DockPanelRequest.hpp` (`C10`).

### 2.9 A pane is MOVED, and the one detach happens off screen (G1, G10, G11)

- **What**: a docking step never makes a widget a top-level window unless it is already hidden. `dockPane()` hands the
  neighbour it is splitting to the new splitter (`setParent(newSplitter->m_splitterWidget)`) instead of detaching it to
  `nullptr` first; `closePane()` hides the pane before taking it out of its splitter.
- **Why**: Qt maps a widget the moment it becomes a top-level one while it is on screen, and the frame created that way
  is destroyed again inside the same event-loop turn - it is never painted, so a user sees a black box. What flashed at
  a startup was exactly that: the docking widget's client area, an untitled `QWidget` still at Qt's default 640x480, so
  its title bar read the application name (`Vine`) rather than a panel's. The window is the library's, the rule is ours
  to state because nothing in the framework may hand a visible widget to `setParent(nullptr)` (`G10`, `G11`).
- **Boundary**: creating a pane IS a top-level construction - the library builds it as a window and docks it right
  after, while it is hidden - so the pane's own `setWindowFlags()` call is the one allowed transition. Closing still
  detaches the pane (a `QSplitter` has no remove), which is why the hide comes first: a hidden widget can become a
  window without anything being mapped, and `expand()` re-adds and shows it. The framework states the same rule for the
  controls it builds detached: `Control::setVisible()` shows a parentless control WITHOUT a window and hands it back on
  attachment (`appfw-ribbon.md` 2.11).

### 2.10 The dock layout owns a pane's extent, not its content (G1, G5, G10)

- **What**: `DockingPaneGeometry` owns the pane metric vocabulary: `defaultPaneSize()` (200 x 200),
  `minimumPaneSize()` (120 x 80) and `makePanePage()` (`QSizePolicy::Ignored` on both axes).
  `DockingPaneContainer` - and the tab group that derives from it - stores the creation size as its declared extent
  and answers `sizeHint()` from it, answers `minimumSizeHint()` from `minimumPaneSize()`, sets
  `QLayout::SetNoConstraint` on its outer layout, and binds every client page through `makePanePage()` when the pane
  is built, when `setPageWidget()` records a replacement, and on a tab group's `QStackedWidget`. `DockPanelManager`
  passes `defaultPaneSize()` when it creates a pane and the `DockPanel` adapter carries no size-policy logic. The
  splitter's stretch factor follows the branch that holds `DockingPaneClient`: `updateAllSplitters()` returns
  whether its subtree contains the central client and propagates that answer through nested splitters, so extra
  window width or height goes to the central area.
- **Why**: `G1`, `G5`, `G10` - a dock pane's extent is dock-layout state. The splitter reads the pane CONTAINER's
  hints, not only the page's, and a page could restore `Preferred` or set a large `minimumSize` after being attached:
  the earlier page-only policy was a convention the content could take back. Measured 2026-12-27, one growing label
  pushed a 200 px right-docked pane to 648 px, and a structure tree whose expansion or selection changed its content
  could do the same. The owning component must state the contract, so every product gets it once and no page can
  overrule it.
- **Boundary**: the page still arranges, scrolls or clips its own children inside the cell the pane gives it. Neither
  its `sizeHint()` / `minimumSizeHint()` nor an explicit `minimumSize` it sets is a pane extent; the page clips or
  scrolls instead of pushing the splitter. The pane's floor is `minimumPaneSize()` for docked cells and floating
  windows alike. A window resize or maximize therefore leaves a docked pane at the extent the dock layout or the
  user's splitter drag gave it; it shrinks only down to `minimumPaneSize()` when the window can no longer hold the
  central area. A product-chosen fixed width per panel, a product-local `Ignored` policy, a page-only policy or
  re-locking splitter sizes after content changes are rejected (`D8`, `D9`).

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Create at the place | `addPanel()` docks the new pane at its side, or as a tab of that side's group | landed |
| F2 | Join the group | the neighbour is the group container; a second panel on a side is a tab | landed |
| F3 | Close hides | the X collapses the panel after `onClosing()`; the wrapper, id and content survive | landed |
| F4 | Expand in place | `expand()` docks a hidden pane into its side's group and shows it | landed |
| F5 | Presence vocabulary | `state()` and its `isX()` cases, `dockArea()` from the live tree, `onScreenChanged` | landed |
| F6 | Panel toggles | `DockPanelToggles`: checked = on screen, click = `toggleOnScreen()` | landed |
| F7 | Start hidden | a product's installer collapses what it docked; nothing in the framework decides it | landed |
| F8 | Commands never ask to close | `collapse()`, `setFloating()`, `pin()` mute the close request handler | landed |
| F9 | State reaches the pane | features applied at registration; a tab member's content swapped through its group | landed |
| F10 | Move, never detach on screen | a side split hands the neighbour to the new splitter; a close hides the pane before the detach, so no docking step maps a window that was on screen | landed |
| F11 | Extent is dock-layout state | pane containers answer layout-owned default/minimum size hints and bind pages as ignored; content changes and window resizes leave pane width, height and size hint unchanged, with extra window space going to the central client branch | landed |

### 3.2 F1 Create at the place

- **Behaviour**: `createPanel()` and `addPanel()` compute the position before the pane exists and pass it to the
  library; a pane that is already attached is docked with the same rule.
- **Constraints**: `C1`, `C2`.
- **Requirements**: `R1`.
- **Acceptance**: `T1`.
- **Caveats**: `P1`.

### 3.3 F2 Join the group

- **Behaviour**: the neighbour is the first pane remembered on the side, expressed as its tab group; the position
  becomes `dockTab`.
- **Constraints**: `C2`, `C3`.
- **Requirements**: `R2`.
- **Acceptance**: `T2`.
- **Caveats**: `P2`.

### 3.4 F3 Close hides

- **Behaviour**: the close callback asks `onClosing()`; a veto leaves the pane untouched, otherwise the panel collapses
  and refuses the library's own close.
- **Constraints**: `C4`.
- **Requirements**: `R3`.
- **Acceptance**: `T3`.
- **Caveats**: `P3`.

### 3.5 F4 Expand in place

- **Behaviour**: `expand()` docks a hidden pane as a tab of its side's group (or alone), shows it unless it is a tab
  child, and announces the change.
- **Constraints**: `C5`.
- **Requirements**: `R4`.
- **Acceptance**: `T2`, `T4`.
- **Caveats**: `P2`.

### 3.6 F5 Presence vocabulary

- **Behaviour**: `state()` names the panel's presence; `isOnScreen()` and the `isX()` queries answer cases of it;
  `onScreenChanged` fires on every transition the wrapper performs; `dockArea()` reads the live tree while the pane is
  docked or tabbed, and the home side while it is collapsed or pinned.
- **Constraints**: `C6`.
- **Requirements**: `R5`.
- **Acceptance**: `T4`.
- **Caveats**: `P4`.

### 3.7 F6 Panel toggles

- **Behaviour**: one checkable, large ribbon button per panel, labelled with the panel's title and showing the panel's
  icon when it states one (`DockPanel::setIcon()`; a null icon is left null, because a panel that says nothing gets no
  invented picture); a click calls
  `DockPanel::toggleOnScreen()`; the button is unchecked when the pane leaves the screen by any path the wrapper
  announces, and that subscription is the only writer of the check state.
- **Constraints**: `C7`.
- **Requirements**: `R6`.
- **Acceptance**: `T5`.
- **Caveats**: `P5`.

### 3.8 F7 Start hidden

- **Behaviour**: nothing in the framework decides a panel's start state. A product's installer docks everything, then
  collapses what it wants hidden, so the side holds one group rather than one splitter per panel.
- **Constraints**: `C8`.
- **Requirements**: `R7`.
- **Acceptance**: `T6`.
- **Caveats**: `P1`.

### 3.9 F8 Commands never ask to close

- **Behaviour**: `collapse()` and `setFloating(true)` remove the pane's close request handler while they drive the
  library, and reinstall it afterwards; `pin()`/`unpin()` reach no path that asks it. Only the close button (and
  `removePanel()`, deliberately) reaches `onClosing()`.
- **Constraints**: `C4`.
- **Requirements**: `R3`, `R8`.
- **Acceptance**: `T7`, `T9`.
- **Caveats**: `P3`.

### 3.10 F9 State reaches the pane

- **Behaviour**: `attach()` applies the panel's title, id and features to the pane it receives, and the default feature
  set is `All`, matching the pane's own; `setContent()` on a tab member replaces the group's page for that tab.
- **Constraints**: `C4`, `C10`.
- **Requirements**: `R9`.
- **Acceptance**: `T10`, `T11`.
- **Caveats**: `P6`.

### 3.11 F10 Move, never detach on screen

- **Behaviour**: `DockingPaneManager::dockPane()` reparents the split neighbour into the new splitter, and
  `closePane()` hides a docked pane before `setParent(nullptr)`. The dock area's client widget, a splitter and a pane
  wrapper therefore never become top-level windows; a pane's own construction is the only one.
- **Constraints**: `C4`.
- **Requirements**: `R9`.
- **Acceptance**: `T12`.
- **Caveats**: `P6`.

### 3.12 F11 Extent is dock-layout state

- **Behaviour**: the pane container's `sizeHint()` / `minimumSizeHint()` are the dock geometry constants and its
  layout never turns content into a minimum-size constraint. Every client page is bound as a pane page
  (`QSizePolicy::Ignored` on both axes) through the container and a tab group's stack. A label whose text grows, a
  tree whose rows expand or whose selection changes, a summary whose count changes, a page that restores its own
  policy, and a page that sets a large minimum size all leave the docked pane's width, height and size hint as the
  dock layout left them; a tab group's extent follows the same rule. Resizing the window gives the extra space to
  the central client branch, so the docked panes keep their width and height and only the central area grows.
- **Constraints**: `C11`.
- **Requirements**: `R10`, `R11`.
- **Acceptance**: `T13`.
- **Caveats**: `P7`.

## 4. Public Interface

| Interface | Contract | Notes |
|---|---|---|
| `DockPanel::state()` | `Detached`, `Collapsed`, `Docked`, `Tabbed`, `Floating` or `Pinned` | the panel's presence, one value; the `isX()` queries are its cases |
| `DockPanel::isOnScreen()` | docked, tabbed or floating | the pane fact, not `Control::isVisible()` |
| `DockPanel::dockArea()` | the side occupied, or the side a collapsed / auto-hidden pane returns to; `None` before the first dock, and for a floating pane | live tree first, recorded home side second |
| `DockPanel::collapse()` | hides and gives the space back; keeps identity, content and side | what the close button does; never asks `onClosing()` |
| `DockPanel::expand()` | docks a hidden pane back into its side's group and shows it | no-op unless hidden; the counterpart of `collapse()` |
| `DockPanel::toggleOnScreen()` | collapse / expand / unpin, the one rule a surface toggling the panel follows | the three answers live on the panel, not on the ribbon |
| `DockPanel::setTitle()` / `setName()` | one label: the pane's title and `UIElement::name()` | either spelling sets both |
| `DockPanel::on_screen_changed` | `Event<DockPanel, EventArgs>` | fires on collapse, expand, pin, unpin, float, close |
| `DockPanel::onClosing()` | `true` lets a close request hide the panel, `false` vetoes it | protected; asked by the close button and by `removePanel()`, never by a command |
| `DockPanelManager::createPanel()` | creates and docks a panel with an explicit id, or a generated one for an empty id | the one factory; the content becomes the pane's client directly |
| `DockPanelManager::addPanel()` | docks at the side, or as a tab of that side's group | registers a panel the caller built; a refusal leaves it the caller's |
| `DockPanelManager::removePanel()` | asks `onClosing()` once, then closes and destroys | the one path that destroys a panel |
| `DockPanelToggles(group, panels)` | adds one checked toggle per panel and keeps the subscriptions | the caller keeps it alive; a panel outlives its toggle |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` A pane is created at the position it will occupy; it is never floated on the way in.
- `C2` A side's placement is one decision (`dockPlacementFor()` -> `DockPlacement`) consumed by one function
  (`dockIntoGroup`), read by the add path, `expand()` and `setFloating(false)`; the neighbour rule inside it
  (`tabNeighbourFor`) reads the live dock tree.
- `C3` The neighbour handed to the library for a tab is the GROUP container, never one of its members.
- `C4` A close request is answered only through the handler the library calls; a framework command removes that handler
  for its duration and never asks `onClosing()` itself.
- `C5` `expand()` shows a pane only when it is not a tab child (as `dockIntoGroup()` does for every path that places).
- `C6` `state()` is the panel's presence; the `isX()` queries are its cases, and only the wrapper's own transitions
  announce a change.
- `C7` A toggle's label is the panel's title and its picture is the panel's icon; the toggle object is destroyed no
  earlier than its buttons.
- `C8` A start state is stated by the installer that docks the panel, not by the manager.
- `C9` `removePanel()` asks `onClosing()` once, whatever the panel's state, before it closes the pane.
- `C10` The public SDK headers name no docking-library type: the close-request hook is declared by name in
  `DockPanel.hpp` and defined in `DockPanelRequest.hpp`, which is private to the implementation.
- `C11` A pane container's `sizeHint()` is its declared creation extent (default from `DockingPaneGeometry`),
  `minimumSizeHint()` is `DockingPaneGeometry::minimumPaneSize()`, its outer layout uses `SetNoConstraint`, and every
  client page is bound by `makePanePage()` (`QSizePolicy::Ignored` on both axes); neither the page's size hints nor
  its explicit `minimumSize` determine a pane's or tab group's extent.

### 5.2 Requirements (R#)

- `R1` A refused add leaves the caller owning the wrapper; a successful one takes it into the manager.
- `R2` Two panels on one side are two tabs of one group, in add order.
- `R3` A vetoed close leaves the pane exactly as it was, state included.
- `R4` Restoring every panel of a side rebuilds the group it started with.
- `R5` `dockArea()` never answers `None` for a panel that was docked and is now hidden.
- `R6` A panel hidden by any wrapper transition unchecks its toggle without a poll.
- `R7` A product that starts its panels hidden still creates them docked first.
- `R8` `removePanel()` asks the panel once, docked and tabbed alike, and a veto leaves the pane exactly as it was.
- `R9` A panel declared `DockFeatures::None` has no close button, and `content()` names only what the pane shows.
- `R10` A content page whose text, expansion, selection, size policy or explicit minimum size changes leaves its
  docked pane's width, height and size hint unchanged, before and after `setContent()`, for single panes and tab
  groups alike.
- `R11` A window resize or maximize takes the extra width or height in the branch containing the central client,
  leaving every docked pane's width and height unchanged unless the window can no longer hold the central area and
  the pane's floor.

### 5.3 Invariants (N#)

- `N1` The manager never destroys a panel because of a close; only `removePanel()` destroys one.
- `N2` A panel's id, content and remembered side survive every state change.
- `N3` A pane that is a tab child is never shown through its container.
- `N4` A pane's extent is dock-layout state: its container's size hints are its declared creation extent and the dock
  geometry minimum, no content-driven layout request or page constraint changes its width or height, and a window
  resize gives the extra space to the branch containing the central client rather than to a docked pane.

## 6. Caveats and Traps

### 6.1 P1 A pane that is docked but not shown

- **How it fails**: a pane created at a side is invisible when the splitter that receives it is already laid out -
  `createPane()` shows only a floating pane, and `QSplitter` does not show a child that was never shown. The panel
  exists, is docked, and nobody can see it.
- **How to detect it**: after `addPanel()`, ask the pane widget for `isVisible()`.
- **How to prevent it**: the manager shows a docked pane right after docking it (and never a tab child); a panel that
  is meant to start hidden is collapsed explicitly afterwards (`F7`).

### 6.2 P2 A tab child's container is a window

- **How it fails**: calling `show()` on the container of a tab child pops it out as a top-level window, because the
  container keeps its `Qt::ToolTip` window flags from the library's floating path; the page also stays in the group's
  stack, so the picture appears twice.
- **How to detect it**: `xwininfo -root -tree` while a tab is active lists a small tool window; `isOnScreen()` may still
  say true.
- **How to prevent it**: `expand()` and `addPanel()` show only a pane whose state is not `Tabbed`.

### 6.3 P3 A framework command that reaches the library's close path

- **How it fails**: a command of ours can drive the library through a path that asks the close request handler -
  `mgr->closePane()` from `collapse()`, and `floatPane()` on a tab member. The handler runs `onClosing()` (a product's
  save prompt) and collapses the panel the command was about to float, so a drag out of a tab prompts, announces
  "hidden", and then floats the pane anyway.
- **How to detect it**: give a panel an `onClosing()` that counts, then drag a tab out and collapse a tab member. Both
  used to count one request.
- **How to prevent it**: `MutedCloseRequest` removes the handler around every such command (2.7). A flag on one known
  re-entry cannot cover the second path, let alone the next one the library grows.

### 6.4 P4 Following a pane with a subscription

- **How it fails**: a slot that captures a button survives the button if the panel outlives it; the next
  `onScreenChanged` writes into a destroyed widget.
- **How to detect it**: destroy the ribbon before the panels and toggle a panel.
- **How to prevent it**: keep the toggles object for the window's lifetime (a plugin member); its destructor cancels
  the subscriptions, which is the safe direction in either teardown order. The other order is not supported: a panel
  destroyed while its toggle exists (`removePanel()`) leaves the button naming a dead panel, and the header says so.

### 6.5 P5 A toggle that is only set when it is built

- **How it fails**: a panel hidden by its own close button leaves the checkbox checked, so the next click hides
  nothing and the surface disagrees with the window.
- **How to detect it**: close a panel with its X and look at the ribbon.
- **How to prevent it**: subscribe to `onScreenChanged` instead of setting the state once (`DockPanelToggles` does).

### 6.6 P6 A tab member's content lives in the group's stack

- **How it fails**: a tab member is shown by the group's `QStackedWidget` page, which IS its client widget. Setting the
  container's client reparents the new widget into the container the window does not show, so the tab keeps the old
  page - and a `setContent()` that then deletes the old page leaves the tab empty.
- **How to detect it**: replace the content of a panel that is a tab (the app shell's Tasks dock joins the console's
  group and does exactly this) and look at the tab, or assert the page's parent is a `QStackedWidget`.
- **How to prevent it**: `setContent()` asks `state()` first and swaps the page through the group
  (`replaceClientWidget()`), so a caller does not have to know whether it holds a tab or a pane of its own.

### 6.7 P7 A content page that resizes its own pane

- **How it fails**: a `QLabel`, tree header or summary in a panel changes its `sizeHint` / minimum size hint as the
  document or selection changes, or a page restores `Preferred`/`Expanding` after attachment; the pane's layout
  request reaches the docking `QSplitter`, which grows that pane and shrinks its neighbours while the window did not
  move. Selecting the same item back can shrink it again, so the dock edge keeps moving.
- **How to detect it**: show a right-docked panel with a short label, replace the text with a long one and pump
  events; then restore the page's preferred policy and set a large minimum size and pump again. The pane widens if the
  container's size hint still follows its layout instead of `DockingPaneGeometry`. `DockPanelSizingTest.*` and
  `BrepStudioTest.StructurePanelSelectionSyncDoesNotResizeOrExpandItsDockPane` fail on it.
- **How to prevent it**: keep the extent contract in the pane container (`sizeHint()` / `minimumSizeHint()` from
  `DockingPaneGeometry`, `SetNoConstraint`, `makePanePage()` on every page); never move it back into a product page or
  a one-place policy setter that content can undo.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Keep creating panes floating and docking them afterwards | leaves a top-level window per panel outside the dock tree; the tab path only adopts the client widget, so the window is never visible inside the layout (`G1`, `G10`) | — |
| D2 | Destroy the panel on close and rebuild it when asked for | loses the content and every subscription, and makes a cheap state change into a construction; a hidden pane is a place the window already owns (`G8`, `G14`) | — |
| D3 | Let the library's own close run and ask the pane afterwards | the close is not announced, so no surface can follow it without polling, and a tab member's container is left in a group nobody shows (`G11`) | — |
| D4 | Auto-hide (pin) panels at startup instead of collapsing them | pinning keeps a strip button per panel on the edge and hands the picture a column of buttons; the product asked for hidden panels with a toggle, and the toggle vocabulary is the one a View page already has (`G8`) | — |
| D5 | Keep `dockArea()` answering `None` for hidden panes | the side is what `expand()` acts on, so a caller could not say where a closed panel will return; `isOnScreen()` already answers "not on screen" (`G4`) | — |
| D6 | Let the library's close run and announce on the next event-loop turn (the shape the reference tool uses) | the announce would be asynchronous on exactly one path, so a caller could not read the panel's state right after a close, and a toggle would ask a pane that is still `Tabbed`; muting the request handler keeps one synchronous model (`G3`, `G4`) | — |
| D7 | Keep the remembered side in a Qt property on the pane (`_vn_dockarea`) | the side is a fact of the PANEL, not of the widget: a string key on a foreign object is a second owner nothing enforces, and the neighbour rule no longer needs it at all - the live tree answers (`G1`, `G14`) | — |
| D8 | Let each panel clamp its own width (fixed width, `ResizeToContents`, or a per-panel flag) | copies the same rule into every product and leaves any new content able to resize the dock; a dock-layout fact belongs in the docking geometry contract (`G1`, `G5`, `G7`, `G10`) | — |
| D9 | Set `QSizePolicy::Ignored` on the page only in the `DockPanel` adapter | a page can restore `Preferred` or set an explicit `minimumSize` afterwards, and the splitter still reads the pane container's own size hint; the rule lives in the container that owns the extent (`G1`, `G5`, `G10`) | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | A docked panel is not floating, and is on screen | `GuiTest.DockPanel_ASecondPanelOnASideJoinsTheTabGroup`, `GuiTest.DockPanel_CollapseExpand` |
| T2 | Two panels on one side are tabs; hiding both and expanding them rebuilds the group | `GuiTest.DockPanel_ClosingHidesItAndExpandRejoinsTheGroup` |
| T3 | The close button hides the panel and keeps its side | `GuiTest.DockPanel_TheCloseButtonHidesThePanel` |
| T4 | Every wrapper transition announces itself | `GuiTest.DockPanel_OnScreenChangedFollowsThePanel` |
| T5 | A toggle follows its panel both ways, including a close by the panel itself | `GuiTest.DockPanelToggles_FollowThePanelTheyToggle` |
| T6 | The product docks its panels and starts them hidden; the Panels group offers each one | `ctest -R robotstudio_product_layout` plus the GUI suite (the install path is a plugin `load()`; its panels are the six ids `robotstudio.dock.*`) |
| T7 | A framework command never asks to close: a tab member floated and collapsed asks `onClosing()` zero times | `GuiTest.DockPanel_AFrameworkCommandIsNotACloseRequest` |
| T8 | One panel has one name, and the toggle rule answers all three presences | `GuiTest.DockPanel_TitleIsThePanelsOneName`, `GuiTest.DockPanel_ToggleOnScreenIsThePanelsOwnRule` |
| T9 | Removal asks `onClosing()` once for a docked panel, and a veto keeps it | `DockPanelLifetimeTest.RemoveAsksToCloseWhateverTheState` |
| T10 | Features set before registration reach the pane, and a panel that states none has no close button | `GuiTest.DockPanel_FeaturesReachThePane` |
| T11 | A tab member's content swap lands on its tab page | `GuiTest.DockPanel_ContentCanBeReplacedAfterRegistration` |
| T12 | A side split and a collapse never turn a client area, splitter or wrapper into a top-level window, and nothing that was on screen is shown as one | `GuiTest.DockPanel_DockingNeverShowsAPaneAsItsOwnWindow` |
| T13 | Content changes (text, tree expansion/selection, summary, reset policy, explicit minimum) leave a docked pane's width, height and size hint unchanged at the geometry constants, including a tab group and after `setContent()`; structure-panel selection mirroring also leaves the tree unexpanded; resizing the window gives the extra space to the central client branch and leaves docked pane width and height unchanged | `DockPanelSizingTest.ContentSizeChangesDoNotResizeTheDockedPane`, `DockPanelSizingTest.AStructureTreeExpandingAndSelectingDoesNotResizeThePane`, `DockPanelSizingTest.ContentChangesDoNotResizeATabGroup`, `DockPanelSizingTest.ContentChangesDoNotResizeABottomPanel`, `DockPanelSizingTest.ResizingTheWindowLeavesDockedPaneExtentsAlone`, `DockPanelSizingTest.AContentPageCannotOverrideThePaneExtentContract`, `BrepStudioTest.StructurePanelSelectionSyncDoesNotResizeOrExpandItsDockPane` |

## 9. Status and Evolution

### 9.1 Current status

Landed 2026-12-07: panes are created at their place, a side's second panel joins its tab group, closing collapses a
panel and keeps it, `expand()` rejoins the group, `isOnScreen()` / `dockArea()` / `onScreenChanged` state the pane's
visibility, and `DockPanelToggles` is the surface that follows it. RobotStudio docks its six panels, starts them
hidden and offers them in one toggle group per panel subject (`robotstudio.md` 2.26).

The review batch that followed gave the panel one presence value (`state()`), moved the home side from a Qt property on
the pane into the panel itself, made the neighbour rule read the live tree, reduced placement to one recipe
(`dockIntoGroup`), moved the toggle rule onto the panel (`toggleOnScreen()`), and split "a close request" from "a
framework command" - which removed the re-entry flag and the spurious prompt on floating a tab. Its second half gave the
panel the same answer the pane has for features (applied at registration, `All` by default) and for content (a tab
member's page is swapped through its group), and took the docking library's type out of the public header.

2026-12-08: a startup flashed a black window titled with the application name (`Vine`). It was the docking widget's
client area: `dockPane()` detached the neighbour with `setParent(nullptr)` while it was on screen, and Qt maps a widget
that is visible when it becomes a top-level one - then the next statement put it back and the window died unpainted
(`2.9`). A side split now hands the neighbour straight to the splitter that will hold it, and a close hides the pane
before the detach, which is what "closed" means; `DockPanel::collapse()` no longer relies on a `hide()` that ran after
the library had already made the pane a window. The GUI suite gained `DockPanel_DockingNeverShowsAPaneAsItsOwnWindow`
(`T12`), which fails if a client area, a splitter or a wrapper is ever turned into a window again.

The vocabulary batch renamed the public verbs so one concept keeps one word: `DockPanel::restore()` became `expand()`
(the counterword of `collapse()`; "restore" is layout persistence's word in every docking library, and the vendored one
already has `saveLayout()`/`applyLayout()`), and the toggle family joined `isOnScreen()` as `toggleOnScreen()` /
`onScreenChanged` / `announceOnScreen()`. `DockPanelManager` dropped the `Dock` its own name already carries
(`addPanel()` / `createPanel()` / `removePanel()`), the two unconsumed `create...` overloads went (they made the first
string mean title where the surviving one means id), and `DockPlacement` states its boundary and names its predicate
`isOneDockSide()`. The placement decision is a value (`DockPlacement`, `dockPlacementFor()`) rather than a "slot":
that word already names a command's foreground lane in this namespace, and a signal receiver in Qt's vocabulary.

2026-12-27: a dock pane's extent became dock-layout state (`2.10`, `F11`). The contract lives in the docking
geometry and containers: `DockingPaneGeometry` states default/minimum pane sizes and `makePanePage()`,
`DockingPaneContainer` answers fixed size hints and uses `SetNoConstraint`, and both single panes and tab stacks bind
every page. `DockPanelManager` passes the default size and the `DockPanel` adapter keeps no size-policy patch; a page
cannot take the policy back or set a minimum that pushes the splitter. The regression suite `DockPanelSizingTest` and the BrepStudio
structure-panel case pin the rule, including the page override case.

2026-12-28: resizing or maximizing the window leaves a docked pane at the extent the dock layout gave it (`2.10`,
`F11`, `N4`). `DockingPaneManager::updateAllSplitters()` now returns whether its splitter subtree contains the
central client instead of taking an out-flag, so every parent marks that child branch as stretching; before, a nested
child's answer was not propagated, and a tree with the client two or more splitters deep left its root with stretch 0
on all children while `QSplitter` widened a side pane in proportion to the extra window space.
`DockPanelSizingTest.ResizingTheWindowLeavesDockedPaneExtentsAlone` pins it (`T13`).

### 9.2 Known gaps and backlog

- No layout persistence: a window's arrangement is not saved or restored (`saveLayout()` / `applyLayout()` are unused).
- RobotStudio and BrepStudio offer toggles on their own View pages; MeshStudio's panels are always on screen and are
  not closable, so they need nothing yet.
- `removePanel()` destroys a panel while it is shown; a product that removes a visible panel should collapse first
  if it wants the layout left tidy.

### 9.3 Compatibility and migration

- Vocabulary (2026-12-07, public SDK, source AND binary): `DockPanel::restore()` -> `expand()`,
  `DockPanel::toggleVisibility()` -> `toggleOnScreen()`, `DockPanel::visibilityChanged` -> `onScreenChanged`,
  `DockPanelManager::addDockPanel()` -> `addPanel()`, `createDockPanel()` -> `createPanel()`,
  `removeDockPanel()` -> `removePanel()`. Every in-tree consumer (app shell, mesh|robot studio, test_gui) is migrated;
  no compatibility shim is kept, because the SDK has no released consumer (a shim would be a second answer to the same
  question - `G1`).
- `DockPanelManager::createPanel()` is now the ONLY factory: the `(title, content, area)` and `(title, area)` overloads
  are gone. They had no consumer and made the first string mean a title in one and an id in the other. Migration is
  `createPanel(String(), title, content, area)` for a generated id, or `new DockPanel()` + `addPanel()`.
- Additive on the public SDK: `DockPanel::state()` and `DockPanelState`, `isDocked()`, `toggleOnScreen()`, the
  `setName()` override, and the documented answers of `isOnScreen()` / `dockArea()`. No signature changed, so no
  consumer edit is required.
- `DockPanel::onClosing()` keeps its meaning (a veto); what "allowed" means for the close button is a collapse, not a
  destroy. A caller that expected the pane to be gone relied on behaviour no shipped surface used.
- `DockPanelManager::removePanel()` now asks `onClosing()` for every state. Before, the library's close asked it
  only for a tab member, so a docked panel was destroyed without being asked - the documented contract was not what the
  code did. No product overrides `onClosing()` yet, so nothing changes for a shipped surface.
- `DockFeatures` is now what it says: the panel default is `All` (closable), which is what the pane already did, so a
  product is unchanged; a panel that states `None` loses its close button (none ships that way - the test fixture does,
  on purpose).
- `DockPanel.hpp` no longer names `DockingPaneContainer`: the declaration is private, its type stays in the
  implementation, and no consumer could have completed it (the library's headers are not installed). Source-compatible.
- The pane-extent contract is internal/protocol-level and behaviour-only: `DockingPaneGeometry` and the pane
  containers enforce it without a public appfw API or ABI change. A product whose panel relied on its content's size
  hint or explicit minimum to size the pane can no longer do so; the dock layout (default 200 x 200, minimum 120 x 80)
  and the user's splitter drag own it. Requesting a different initial size would need an explicit panel-size
  declaration, which has no consumer today (`G8`).

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/gui/DockPanel.hpp`, `src/gui/DockPanel.cpp`
- `third_party/DockingPanes/inc/DockingPaneGeometry.h`, `third_party/DockingPanes/inc/DockingPaneContainer.h`,
  `third_party/DockingPanes/src/DockingPaneContainer.cpp`, `third_party/DockingPanes/src/DockingPaneTabbedContainer.cpp`
- `tests/test_gui/DockPanelSizingTest.cpp`, `tests/test_gui/BrepStudioTest.cpp`
  (`StructurePanelSelectionSyncDoesNotResizeOrExpandItsDockPane`)
- `src/fw/appfw/sdk/vine/appfw/gui/DockPanelManager.hpp`, `src/gui/DockPanelManager.cpp`
- `src/fw/appfw/sdk/vine/appfw/gui/DockPanelToggles.hpp`, `src/gui/DockPanelToggles.cpp`
- `src/fw/appfw/src/gui/DockPlacement.hpp`, `src/gui/DockPlacement.cpp`
- `src/fw/appfw/src/gui/DockPanelRequest.hpp` (the close-request hook and its guard, private)
- `tests/test_gui/test_gui.cpp` (`GuiTest.DockPanel*`, `GuiTest.DockPanelToggles*`)

### 10.2 Documents and ADRs

- `apps-product-template.md` 2.11 (a product extends by registering), 3.6 (shell contributions)
- `appfw-ribbon.md` (the group the toggles live in)
- `robotstudio.md` 2.26 (the product's Panels group), 2.10 (what the panels follow)
- `../memory/appfw.md` (the commands and traps this page summarises)

### 10.3 External Sources

- DockingPanes (`third_party/DockingPanes`): `createPane()`, `dockPane()`, `closePane()`,
  `DockingPaneTabbedContainer::replaceClientWidget()` (the page swap this SDK added), `DockingPaneContainer::setPageWidget()` (its record-only half).
