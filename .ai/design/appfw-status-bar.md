# The status bar: registered items, placement and the progress cluster

> **Status**: living (two zones, borrow/return ownership, progress cluster, flat styling, and the registered item
> model, role/side/provider declarations, placement resolver and provider withdrawal (`F4`-`F6`) are landed; see 9.1
> and 9.3)
> **Last verified**: 2026-12-27
> **Scope**: the window's status bar as a framework surface: status items (identity, role, side, provider and
> content), placement/order resolution, query, visibility and provider withdrawal, ownership and lifetime, the
> framework's progress cluster as a registered item, and the flat palette presentation. It excludes what a product
> draws inside its item, the progress registry (`appfw-progress.md`), the selection-domain presenter
> (`appfw-selection.md`), and transient message wording.
> **Sources**: `src/fw/appfw/sdk/vine/appfw/gui/StatusBar.hpp`, `src/fw/appfw/src/gui/StatusBar.cpp`,
> `src/fw/appfw/sdk/vine/appfw/gui/ProgressPresenter.hpp`, `src/fw/appfw/src/gui/ProgressPresenter.cpp`,
> `src/fw/appfw/src/gui/GuiApplication.cpp`, `tests/test_gui/test_gui.cpp` (`GuiTest.StatusBar_*`,
> `ProgressPresenterTest.*`), `src/fw/appfw/sdk/vine/appfw/gui/RibbonPlacement.hpp`,
> `src/fw/appfw/sdk/vine/appfw/gui/BackstagePlacement.hpp`, `src/fw/appfw/sdk/vine/appfw/gui/Backstage.hpp`,
> `src/fw/appfw/src/gui/RibbonBar.cpp`, `src/fw/appfw/src/gui/Backstage.cpp`.
> **Backlog**: `../backlog/appfw-status-bar.md`

## 1. Overview

### 1.1 Problem and background

The first status bar was a `QStatusBar` wrapper with one method, `showMessage()` - and it did not even pass the
timeout through. The framework's progress presenter was not an item at all: `GuiApplication` reached into the native
`QStatusBar` and called `addPermanentWidget()`, so the framework had two roads to the same bar (the wrapper and Qt)
and a product had none. The bar itself was the platform default: a dotted size grip in a frameless window, a
full-height progress widget with a hard-coded English cancel button, and the stage text pushed to the far side of the
bar it described.

The bar then gained two zones and borrowed `Control` items (`addItem(Control*, StatusBarSide)`), with
`Control::name()` as the lookup key and registration order as the only order. That was enough for a framework
progress cluster and a regression test, but not for a shared tool surface:

- A product or the shell cannot anchor a contribution before or after a semantic slot without knowing another
  contributor's registration order; a plugin that loads later lands at the wrong end.
- `Control::name()` is the widget name vocabulary, not a contribution identity; an item with several contributing
  facts (role, side, provider, visibility) has nowhere to state them.
- A plugin that contributes more than one item cannot withdraw them as a group on unload; it must remember each
  controller wrapper.
- Hiding an item is only the widget's own visibility, with no bar-level state to restore it or report it.
- The first real shared consumer is the selection status (`appfw-selection.md` 2.11): one left-side composite item
  holding the mode button and summary readout from one presenter, and AutoCAD-style status bars carry several
  independent tools; a flat list of raw `Control*` + side cannot carry that.

The ribbon and Backstage already solved the same class of problem with an explicit registration model: stable id,
semantic role, placement relative to siblings, status-bearing resolution, provider-based withdrawal and visibility
separate from removal (`appfw-ribbon.md`, `appfw-backstage.md`). The status bar follows that model, in its own
two-zone geometry.

### 1.2 Goals

- One registered item type: `StatusBarItem` carries a stable `id`, a semantic `role`, a `side`, a `provider` and one
  content `Control`.
- One placement vocabulary: `StatusBarPlacement` supports append, before/after by id and before/after by role,
  resolved only against already-registered items on the same side, with a status and a log line for every outcome.
- One management surface: lookup by id or role, ordered enumeration, show/hide, removal and removal by provider.
- One ownership contract: the bar owns an item's native container widget, the caller keeps the item wrapper, and
  content is one explicit child of the item (mirroring `BackstagePage::setBody()`).
- The framework's progress cluster is an ordinary registered item with a stable id, the `Activity` role, the left
  side and the `appfw` provider.
- One look: flat palette-driven chrome, a stable fixed row height, padded vertically centred item cells, a compact
  progress cluster with palette-driven glyphs, no size grip, a hairline separator.

### 1.3 Non-goals

- No persisted user visibility or reordering, no right-click status-bar customisation menu, no drag-to-reorder
  layout. `setItemVisible()` is programmatic management, not a user setting; persistence waits for a consumer
  (`G8`, backlog `T1`).
- No overflow menu or grouping of many right-side tools; the current layout is one row (`G8`, backlog `T2`).
- No terminal/pinned policy or numeric priority field; side plus role/id placement already answers placement, and a
  new ordering rule waits for a consumer that cannot express itself with it (`G8`).
- No status-bar command vocabulary: an item is presentation, and a mutating surface either runs a command or, for
  view interaction state such as the selection domain, calls the view ability that owns that state
  (`appfw-command-binding.md` 2.10; `appfw-selection.md` 2.11).
- No per-theme stylesheet, no third zone, and no direct native `QStatusBar` road onto items.
- No automatic command binding (enabled/tooltip/checked/hidden from `CommandBinding`) for status items; that waits for
  command-toggle status tools (backlog `T3`).

### 1.4 One-paragraph conclusion

**The status bar is a registered model of `StatusBarItem`s in two ordered zones: identity is an explicit id,
semantics are a role, placement resolves backwards within one side, management and query read the same logical order
the bar displays, visibility is separate from registration, and the framework's progress cluster is simply the first
registered left-side item.**

## 2. Design Points

### 2.1 Two zones, one logical order, side fixed at registration (G1, G4)

- **What**: `StatusBarSide::Left` is the normal-widget zone beside the transient message area; `StatusBarSide::Right`
  is the permanent indicator zone. Within one side the resolved placement order is the display order, read left to
  right. `numItems()` / `itemAt()` read one logical order: the left block first, then the right block, each in
  resolved visual order (left to right). The side is the item's own declaration (`StatusBarItem::setSide`) read when
  it is added; moving an item to another side is `removeItem()` then `addItem()`, never an in-place move.
- **Why**: `G1` - one order vocabulary for a caller walking the bar, while the two zones stay distinct because the
  message area and Qt's permanent widgets are distinct. `G4` - the side is a property of what the item is for ("a
  status readout beside the message" vs "a permanent right-side indicator"), not an argument threaded through every
  query.
- **Boundary**: no third zone; no in-place side change. Qt's left and right widget groups mirror the logical order
  and are never edited directly (`2.5`).

### 2.2 An item is a registered contribution with an explicit identity, role, side and provider (G1, G4, G12)

- **What**: `StatusBarItem` is a `Control` wrapper around its own native container with one content `Control`
  (`setContent()` / `content()`). Its declared metadata (defaults: empty id/provider, `None` role, `Left` side):
  - `id`: ASCII stable identity, unique among non-empty ids across both sides; empty means "not addressable/anchor
    target", as in the ribbon and Backstage.
  - `role`: `StatusBarItemRole`, a framework vocabulary whose numeric values are part of the plugin ABI and are only
    added to. `None = 0`; `Activity = 100` (framework progress/activity); `Document = 200` (current-document state
    such as the selection-domain switcher); `UserRole = 0x8000` for host/plugin roles (custom roles start at
    `UserRole + n`). A new named role lands only with a consumer.
  - `side`: `Left` or `Right`, read at add time.
  - `provider`: contributor id (a plugin or host id) for group withdrawal; empty never matches removal.
- **Why**: `G1` - identity (`id`), semantic slot (`role`) and owner (`provider`) were previously conflated with
  `Control::name()` or not representable at all. `G4` - a producer declares what an item is before adding it; the bar
  never guesses from object pointers or widget names. `G12` - the type sits beside `RibbonTab` / `BackstagePage` as
  the one status-surface registration object.
- **Boundary**: `id`, `role`, `side` and `provider` are set before `addItem()` and read at add time; mutating them
  afterwards does not move or re-key the entry (matching `appfw-ribbon.md` P2). `Control::name()` remains the widget
  name and is not the status item id. There is no item-kind enum: what an item presents is its content control.

### 2.3 The item is a container; its content is one borrowed child (G4, G10)

- **What**: `StatusBarItem` constructs its own container widget with one content slot.
  `setContent(Control* content)` installs one content control: it reparents the content's native widget into the
  container, clears the content wrapper's owns-native flag (the `BackstagePage::setBody()` body rule) and remembers
  the wrapper for `content()`. `nullptr`, the item itself, and a control with no native widget are refused (`false`,
  the existing content stays); installing the already-installed content is a no-op (`true`). Replacing content first
  removes the previous native widget from the container, unparents it and restores that wrapper's owns-native flag,
  then installs the new one; the installed widget is shown whenever the container is shown. `setContent()` may be
  called before or after `addItem()` and the container updates in place. Content stays caller-owned and must stay alive
  while installed; a control is installed in at most one item at a time, and moving one out of its current item
  requires replacing it there first (which returns it, N7). **One user-facing cluster is one item**: controls that
  must stay together (for example the selection mode button and its summary label) are children of one content
  `Control`, never sibling `StatusBarItem`s. Side, role, placement and visibility are item-level facts; internal
  layout, spacing and alignment belong to the content widget. Adding, hiding, removing or anchoring other items can
  therefore never split or reorder a cluster's controls.
- **Why**: `G10` - one wrapper around one widget with one owner per fact. Letting callers add arbitrary widgets
  directly to a `QStatusBar` or pass a `Control*` with no item record is what forced the old API to borrow
  `Control::name()` as metadata. An item that needs several controls builds them inside one content `Control`; the
  composite keeps one placement/visibility/withdrawal unit instead of turning layout position into a second
  ownership fact (`G1`).
- **Boundary**: while added, the bar's native widget owns the item container (Qt parent) and destroys it with the
  window; the container owns the installed content's native widget. The container is the framework's item cell:
  a layout with 6 px horizontal padding and zero vertical inset holds the content, centres it vertically
  (`Qt::AlignVCenter`), derives its width from the content's size hint and imposes no row height of its own (`2.9`).
  The item wrapper is caller-owned and must not be deleted while added; after `removeItem()` it owns the container
  again. Content wrapper lifetime is the caller's and it is deleted after the item wrapper (as `BackstagePage` states
  for its body).

### 2.4 Placement resolves order; anchors are one-directional and side-local (G1, G3, G9, G11)

- **What**: `StatusBarPlacement` reuses `PlacementWhere` (`Append`, `Before`, `After`) with factories
  `append()`, `before(id)`, `after(id)`, `before(role)`, `after(role)`; exactly one anchor is required for a relative
  placement, otherwise `InvalidAnchor`. The resolver works as the ribbon/Backstage resolver does, per side:
  - anchors resolve only against items already registered on the **same side**: an id matches that entry, a role
    matches the first entry with that role in the side's current logical order; an anchor cannot name the item being
    added or a later item, so resolution is single-pass and acyclic;
  - `append()` places a role-less item at the end of its side; a role-bearing item goes before the first same-side
    entry whose non-`None` role value is strictly greater, or at the end when none is, so role-bearing items sort by
    role value (equal roles keep registration order) while role-less items are skipped and never moved;
  - `before/after(id|role)` places immediately next to the matched entry; explicit anchors are not constrained by role
    ordering;
  - a missing anchor falls back to the position `append()` would choose for this item and reports `PlacedByFallback`;
  - a duplicate non-empty id is refused (`DuplicateId`), adding the same item object twice reports `AlreadyAdded` with
    the existing entry's logical index, and an item with no content is refused (`MissingContent`);
  - `InvalidAnchor`, `DuplicateId` and `MissingContent` add nothing and return `index == -1`; every outcome is
    returned in `StatusBarPlaceResult { status, index }` and a refusal logs once; nothing throws for a layout refusal;
  - once resolved, an entry's position is fixed: removing another item never re-resolves or reorders the rest.
  - refusals are decided before any native change and in a fixed precedence: `AlreadyAdded`, `DuplicateId`,
    `MissingContent`, `InvalidAnchor`; the first refusal is the result.
- **Why**: `G1` - one order resolver for both sides; a new item can only anchor backwards, so the resolution is
  single-pass and cyclic orders cannot be expressed (`G3`, `G11`). `G9` - a new contributor places itself by a
  framework role or an id without editing the bar. Reusing `RibbonPlacement`'s status vocabulary keeps the three
  contribution surfaces consistent while the side is the status bar's own axis.
- **Boundary**: no cross-side anchors (an anchor on the other side is "not found"); no terminal policy (the status
  bar has no fixed suffix in its contract); no `order` field and no dependency graph. A role orders only appended
  role-bearing items; an explicit anchor may place an item before a lower role.

### 2.5 The logical order is the truth; the native bar mirrors it (G1, G6, G11)

- **What**: `StatusBar` keeps the registered entries in one logical order (left block, then right block, each in
  resolved order). Adding an item resolves its position once; structural changes (add/remove) align Qt's widgets with
  the stored logical order via the side's insertion point (`insertWidget` for the left zone, `insertPermanentWidget`
  for the right zone), and never recompute the order of existing entries. Hidden items are absent from the native
  layout while staying in the registered list (`2.6`). `numItems()` / `itemAt()`, `findItem(id)` and `findItem(role)`
  all read that logical list; `findItem(role)` returns the first match in logical order and `None` never matches.
- **Why**: `G1`, `G11` - callers and tests need one answer for order, and physical widget order drifting from it is
  the classic `RibbonBar` defect this rule removes. `G6` - consistent with the ribbon's logical-order-mirrors-physical
  rule.
- **Boundary**: no public API exposes Qt indices; a hidden item keeps its position in the registered list.

### 2.6 Visibility is separate from registration; provider removal is group withdrawal (G1, G4, G10)

- **What**:
  - `setItemVisible(item, bool)` / `isItemVisible(item)` show or hide an added item without moving or deleting it; an
    item is visible by default after `addItem()`, `setItemVisible()` ignores an item not added, and `isItemVisible()`
    is false for an item not added or hidden. A hidden item stays registered, addressable, in logical order and
    available as an anchor, but is removed from the native layout and hidden while the bar retains ownership (unlike
    `removeItem()`, which unparents and returns it); showing it again reinserts it at its logical position (same
    semantics as `Backstage::setPageVisible()`). Visibility is bar state, not `Control::setVisible()`.
  - Visibility is per registration: removing an item drops its visibility state, so adding it again starts visible.
  - `removeItem(item)` drops the record and returns the native container hidden and unparented, restoring the item
    wrapper's owns-native flag (`2.10`); `removeItems(provider)` does the same for every item whose provider matches
    (hidden items included) and returns the count (empty provider matches nothing; never deletes wrappers). A plugin's
    `unload()` calls `removeItems(<owner>)` (or `removeItem` per item), then deletes its item and content wrappers.
- **Why**: `G1` - "off the bar for now" and "not contributed" are two different facts; `G10` - a plugin's whole
  contribution withdraws in one call instead of a hand-maintained list, matching `Backstage::removePages(provider)`.
  `G4` - hidden items still answer queries, so a caller can restore one by id/pointer without remembering its former
  index.
- **Boundary**: the bar never deletes a wrapper or content wrapper; provider is a label for grouping, not a
  permission boundary.

### 2.7 The progress cluster is a registered item (G1, G7)

- **What**: `GuiApplication` creates `ProgressPresenter`, wraps it in a `StatusBarItem` with id
  `appfw.statusbar.progress`, role `Activity`, side `Left`, provider `appfw`, installs the presenter as its content
  and registers it with `append()`. `GuiApplication::progressPresenter()` keeps returning the borrowed presenter for
  the shell's `tasksRequested` connection. `GuiApplication` owns the item and presenter wrappers and releases them
  after the bar no longer holds the item (`2.10`). The item's own layout stays the presenter's (`2.9`, F3): slim
  square-cornered progress track, fixed-width percentage readout, close-glyph cancel control, task-glyph background
  badge, elided stage label; its content and timing remain `appfw-progress.md` 2.6.
- **Why**: `G1` - the framework uses the same registration road as any contributor and names its own cluster in the
  same vocabulary. `G7` - the progress cluster's presentation stays inside its presenter; the status bar only
  places and owns its container.
- **Boundary**: the framework adds no native `QStatusBar` call; `showMessage()` remains the transient message road
  and does not create a registered item.

### 2.8 Presentation only; mutation belongs to a command or a view ability (G2, G4)

- **What**: the status bar owns placement, metadata, visibility and native lifetime. It holds no command registry,
  no document state and no selection state. An item whose user gesture changes state either dispatches a
  `CommandManager` command or calls the capability that owns view state (for example `SelectionDomains` on the
  current view, `appfw-selection.md` 2.10-2.11). An item's content remains responsible for its own content layout
  and look.
- **Why**: `G2` - the bar stays a frame surface with no domain knowledge; `G4` - one mutation route per state, not a
  second command-like behaviour hidden in a status widget. The status bar's old non-goal ("no status-bar command
  vocabulary") still holds: command items are a separate capability (backlog `T3`).
- **Boundary**: no enablement/checked binding on `StatusBarItem` yet; a content control that needs command display
  state binds it itself or waits for backlog `T3`.

### 2.9 One flat look, stable row height and padded item cells (G6, G10, G12)

- **What**: the bar draws a hairline top separator (`rgba(127,127,127,60)`, which reads on light and dark), disables
  the size grip (a frameless window has no corner to pair it with), keeps the style's background/text so the theme
  needs no second rule, and fixes its row height from its font metrics (`font height + 14 px`; 28 px at the default
  font) rather than from the tallest current item. Adding, hiding, showing or removing an item therefore never
  resizes the bar or moves the central area below it. Each `StatusBarItem` container keeps 6 px horizontal padding
  with no vertical inset and centres its content vertically (`Qt::AlignVCenter`); an item's content stays about one
  row tall and a larger surface belongs in a dock panel or dialog. The progress cluster's order is slim progress
  track (108 x 10 px, square-cornered palette-highlight chunk, no border radius), fixed-width percentage readout beside
  it, flat close-glyph cancel control (18 x 18 px), compact task-glyph plus count background badge (18 px pill), and
  stage label last
  (elided to 260 px, full text in the tooltip). The percentage cell is right-aligned and reserved at a fixed width
  even while the track is indeterminate (empty), so the controls after it never move when progress starts, stops or
  changes value; only the stage label changes width. The track hides its own text and shows no percentage over the
  chunk. The cancel and badge glyphs are painted in the palette's text/disabled colours and re-tint on a theme
  change; their tooltips and accessible names carry the translated `Cancel operation` / `Background %1` phrases.
- **Why**: `G6`, `G12` - status bar chrome follows the same palette/separator rules as the Backstage and dock chrome.
  `G10` - a fixed row and fixed-width controls keep layout cost and jitter bounded; a separate percentage readout
  stays legible on a partly filled track, and palette-painted glyphs stay legible across light and dark themes.
- **Boundary**: the order inside the cluster is the presenter's; the bar owns the row height and the item container
  owns the horizontal padding/centring. The bar still imposes no per-item height beyond that row. A content control
  that needs a larger surface is a dock panel or a dialog, not a status item.

### 2.10 Ownership and lifecycle (G4, G10)

- **What**: `addItem()` clears the item wrapper's owns-native flag and takes its container into the bar's native
  widget as a Qt child (`addWidget()` / `addPermanentWidget()` / insertion mirror), so the bar destroys the container
  with the window; the wrapper does not delete itself when the container goes away, it stays a caller-owned wrapper
  whose native object is gone. `removeItem()` removes the container from the bar, hides and unparents it, restores
  the item wrapper's owns-native flag (so the wrapper owns the container again and deleting it destroys the container
  and its content widget) and drops the record. `removeItems(provider)` does the same for every match. Content
  ownership follows `2.3`. A plugin deletes its item wrapper first and its content wrapper second after removing the
  item; a wrapper deleted while still added leaves the bar holding a dead entry (P1). The framework's
  `GuiApplicationData` keeps the progress item and presenter wrappers alive until after the main window and its status
  bar are destroyed (or removes the item before deleting them).
- **Why**: `G4` - one owner per native object; `G10` - no copied widgets, no hidden second owner. This is the existing
  borrow/return contract extended to an item container and a content child.
- **Boundary**: the bar never owns wrappers; the item neither owns its content wrapper nor deletes its content; the
  bar deletes a container only by destroying its native bar (and never via `removeItem()`/`removeItems()`). An item
  is added to at most one bar at a time; moving it to another bar is `removeItem()` then `addItem()`.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Two zones and one logical order | left status zone then right permanent zone; `numItems()`/`itemAt()` walk one order | landed (two zones and logical order; the old raw `addItem(Control*, side)` replaced by F4-F6) |
| F2 | The progress cluster is an item | `GuiApplication` registers the presenter; the badge seam is unchanged | landed (registered left-side item `appfw.statusbar.progress` with `Activity`/`appfw`) |
| F3 | The cluster's reading order and look | slim track, fixed-width percentage, glyph cancel, icon+count badge, message (elided); flat palette styling | landed |
| F4 | Registered status item | `StatusBarItem` with id, role, side, provider and one content control | landed |
| F5 | Placement resolution | `StatusBarPlacement` anchors by id/role on one side; role order; fallback and refusal statuses | landed |
| F6 | Query, visibility and withdrawal | lookup by id/role, logical enumeration, show/hide, remove and removeItems(provider) | landed |

### 3.2 F1 Two zones and one logical order

- **Behaviour**: left items join the normal-widget zone (the transient message replaces them while it shows, P2);
  right items join the permanent indicator zone; `numItems()` counts all registered items and `itemAt()` returns the
  left block then the right block in logical order. The side is fixed when an item is added.
- **Constraints**: `C1`, `C2`.
- **Requirements**: `R1`.
- **Acceptance**: `T1`.
- **Caveats**: `P1`, `P2`.

### 3.3 F2 The progress cluster is an item

- **Behaviour**: `GuiApplication` registers the progress presenter as a left-side `StatusBarItem` with id
  `appfw.statusbar.progress`, role `Activity` and provider `appfw`; `progressPresenter()` keeps returning the borrowed
  presenter for the shell's `tasksRequested` connection. The cluster's own order and look stay F3.
- **Constraints**: `C5`, `C6`.
- **Requirements**: `R3`, `R4`.
- **Acceptance**: `T2`, `T3`.
- **Caveats**: `P1`.

### 3.4 F3 The cluster's reading order and look

- **Behaviour**: slim square-cornered progress track (108 x 10 px, no border radius, no text painted on the chunk),
  fixed-width percentage readout beside it (blank but space-reserved while indeterminate), flat painted close-glyph
  cancel control, compact task-glyph plus count background badge, elided stage label last; no size grip; fixed stable
  row height from font
  metrics; hairline top separator; bar, percentage and message appear/disappear together and a cluster kept for only
  the badge or the hide delay shows none of them (`appfw-progress.md` 2.6).
- **Constraints**: `C8`.
- **Requirements**: `R7`.
- **Acceptance**: `T3`.
- **Caveats**: `P3`.

### 3.5 F4 Registered status item

- **Behaviour**: a caller creates a `StatusBarItem`, sets `id`, `role`, `side`, provider and content before
  `addItem()`, and registers it through the placement overload. The bar reads those fields once at add time;
  `item->content()` answers the content control. `StatusBarItem` is the container; `setContent()` installs one
  content control, refuses null/self/no-native and hands a replaced content back to its wrapper; add refuses an item
  with no content with `MissingContent`.
- **Constraints**: `C4`, `C9`, `C10`.
- **Requirements**: `R1`, `R2`, `R5`.
- **Acceptance**: `T1`, `T4`, `T7`.
- **Caveats**: `P4`, `P5`.

### 3.6 F5 Placement resolution

- **Behaviour**: `append()` puts a role-less item at the end of its side and a role-bearing item before the first
  same-side role-bearing item with a greater role value (else at the end); `before/after(id|role)` resolve against
  already-registered same-side items (role match = first in logical order). A missing anchor falls back to the
  position `append()` would choose for the item with `PlacedByFallback`; two/zero anchors are `InvalidAnchor`;
  duplicate non-empty id is `DuplicateId`; the same object twice is `AlreadyAdded` with its existing index; each
  refusal logs once and adds nothing, returning `index == -1` for `DuplicateId`/`InvalidAnchor`/`MissingContent` and
  the existing index for `AlreadyAdded`. Resolved positions stay fixed when other items are removed.
- **Constraints**: `C4`, `C11`.
- **Requirements**: `R1`, `R2`, `R5`.
- **Acceptance**: `T4`, `T5`.
- **Caveats**: `P4`, `P6`.

### 3.7 F6 Query, visibility and withdrawal

- **Behaviour**: `findItem(id)` matches exact id (`empty` never matches); `findItem(role)` returns the first
  registered item with that role in logical order (`None` never matches); `numItems()`/`itemAt()` include hidden
  items; `setItemVisible()`/`isItemVisible()` toggle bar visibility (default visible; unadded item ignored/false)
  without changing registration, order or anchor eligibility (removing drops visibility state, so a re-add starts
  visible); `removeItem()` returns the native container hidden/unparented and restores the item wrapper's ownership;
  `removeItems(provider)` removes every item of one provider (hidden included) and returns its count without touching
  wrappers.
- **Constraints**: `C2`, `C3`, `C7`.
- **Requirements**: `R6`, `R8`, `R9`.
- **Acceptance**: `T6`, `T7`.
- **Caveats**: `P7`.

## 4. Public Interface

### 4.1 StatusBarItem

The shared vocabulary (`StatusBarSide`, `StatusBarItemRole`) moves to `Gui.hpp` beside `PlacementWhere` and the
ribbon/Backstage roles. `StatusBarItem.hpp` and `StatusBarPlacement.hpp` sit beside `StatusBar.hpp`; `StatusBar.hpp` <!-- drift-ok -->
includes both, so including it alone suffices.

| Interface | Contract | Notes |
|---|---|---|
| `StatusBarSide` | `Left` / `Right`, `std::uint8_t`; default `Left` | declared on the item; read at add time |
| `StatusBarItemRole` | `None = 0`, `Activity = 100`, `Document = 200`, `UserRole = 0x8000` (`std::uint16_t`; values stable ABI; custom roles `UserRole + n`) | semantic slot and append order only; new named roles need a consumer | <!-- drift-ok -->
| `StatusBarItem` | `Control` container with `id()/setId()`, `role()/setRole()`, `side()/setSide()`, `provider()/setProvider()`, `content()/setContent(Control*)` | defaults: empty id/provider, `None`, `Left`; metadata read at add time; one borrowed content control; ownership follows `2.3` | <!-- drift-ok -->
| `setContent(Control*)` / `content()` | installs one content control into the container; false for null, the item itself or no native widget (existing content stays); true for accepted/re-installed; replacing hands the prior widget back to its wrapper | may be called before or after add; content wrapper does not own its native widget while installed; caller keeps it alive | <!-- drift-ok -->

### 4.2 Placement (`StatusBarPlacement`, beside `RibbonPlacement` / `BackstagePlacement` conventions)

| Interface | Contract | Notes |
|---|---|---|
| `StatusBarPlacement::append()` | role-less item at the end of its side; role-bearing item before the first same-side item with a greater role value (role-less items skipped, never moved) | anchor-less placement; role-bearing ties keep registration order | <!-- drift-ok -->
| `StatusBarPlacement::before/after(id)` | anchor to a sibling id on the same side | missing anchor falls back to the item's `append()` position and reports `PlacedByFallback` | <!-- drift-ok -->
| `StatusBarPlacement::before/after(StatusBarItemRole)` | anchor to the first sibling with that role in logical order on the same side | same fallback rule | <!-- drift-ok -->
| `StatusBarPlaceStatus` | `Placed`, `PlacedByFallback`, `DuplicateId`, `AlreadyAdded`, `InvalidAnchor`, `MissingContent` | one outcome vocabulary shared with the ribbon/Backstage placement style | <!-- drift-ok -->
| `StatusBarPlaceResult` | `{ status, index }`; `index` is the item's logical index across both sides (hidden items included) when it is in the bar (`Placed`, `PlacedByFallback`, and `AlreadyAdded` naming the existing entry), `-1` for `DuplicateId`, `InvalidAnchor`, `MissingContent` | returned by `addItem()` | <!-- drift-ok -->

### 4.3 StatusBar

| Interface | Contract | Notes |
|---|---|---|
| `StatusBar::addItem(StatusBarItem*, const StatusBarPlacement&)` | registers an item by its declared side and resolves its order; returns `StatusBarPlaceResult`; null item throws `vn::Exception` (`ARGUMENT_NULL`) like the other bars; item with no content returns `MissingContent` | legacy `addItem(Control*, StatusBarSide)` is replaced (see 9.3); clears the item wrapper's owns-native flag | <!-- drift-ok -->
| `StatusBar::removeItem(StatusBarItem*)` | drops the record; native container hidden and unparented; restores the wrapper's owns-native flag; false when absent | caller still owns item and content wrappers |
| `int StatusBar::removeItems(const String& provider)` | removes every item with that non-empty provider (hidden included) and restores their wrappers; returns the removed count | provider withdrawal for plugin unload | <!-- drift-ok -->
| `StatusBar::findItem(const String& id)` / `findItem(StatusBarItemRole role)` | exact id lookup / first role match in logical order (hidden included); empty id and `None` never match | returns `StatusBarItem*` | <!-- drift-ok -->
| `int StatusBar::numItems()` / `itemAt(int index)` | logical order: left block then right block; includes hidden items | `itemAt` returns `StatusBarItem*` | <!-- drift-ok -->
| `void StatusBar::setItemVisible(StatusBarItem*, bool)` / `bool isItemVisible(const StatusBarItem*)` | bar-level visibility independent of registration, order and anchors; visible by default after add; unadded item is ignored by set and false from `isItemVisible`; hidden native widget stays owned by the bar but leaves its layout | same semantics as `Backstage::setPageVisible` | <!-- drift-ok -->
| `StatusBar::showMessage(const String& msg, int timeout_ms = 0)` | transient left message; timeout passed to Qt; 0 keeps it until the next message | unchanged signature |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` A status item is a `StatusBarItem` declaring metadata (`id`, `role`, `side`, `provider`) and one content
  `Control`; `Control::name()` is not an item identity; an item with no content is refused at add with
  `MissingContent`.
- `C2` There are exactly two zones (`Left`, `Right`); side is fixed at add time and moving is remove plus add.
- `C3` A non-empty id is ASCII, unique across both sides, and never translated; roles and `StatusBarSide` values are
  stable ABI and only added to; `None` carries no semantic role; custom roles start at `UserRole + n`.
- `C4` Placement anchors resolve only against items already registered on the SAME side; id matches that entry and a
  role matches the first entry with that role in current logical order; an `Append` role-bearing item sorts by role
  value among role-bearing items on that side, role-less items skipped and never moved; a missing anchor uses the
  item's `append()` position; once resolved, positions stay fixed when other items are removed.
- `C5` The bar's native widget owns an added item's container; while added the container owns the installed content's
  native widget; wrappers stay caller-owned and are never deleted by the bar; `removeItem`/`removeItems` never delete
  wrappers or widgets and restore the item wrapper's owns-native flag.
- `C6` The framework progress cluster is registered through `addItem()` as an ordinary item (id
  `appfw.statusbar.progress`, role `Activity`, side `Left`, provider `appfw`), not through a native `QStatusBar` call.
- `C7` Logical order is left block followed by right block, each in resolved order; visible native widgets mirror it
  and hidden items stay in the registered list.
- `C8` Progress cluster order is slim track, percentage readout, cancel control, background badge, stage label; the
  track paints no text and has square corners (no border radius on track or chunk), the percentage readout keeps a
  fixed width (blank while indeterminate), the cancel control is a fixed-size palette-painted glyph button, the badge
  is an icon plus count pill, and only the stage label resizes (elided to 260 px).
- `C9` `StatusBarItem` metadata (`id`, `role`, `side`, `provider`) is read when the item is added; changing it after
  add has no effect on the running entry; the side is fixed until remove/add.
- `C10` Container/content ownership follows `BackstagePage`'s body rule: the item reparents the content widget, clears
  the content wrapper's owns-native flag and must not delete it while installed; a content control is installed in at
  most one item at a time.
- `C11` A placement failure returns its status and logs once; nothing throws for a layout refusal, and nothing is
  added unless the status is `Placed`/`PlacedByFallback`; `AlreadyAdded` returns the existing logical index.

### 5.2 Requirements (R#)

- `R1` One logical order answers `numItems()`/`itemAt()`: left block first, then right block; within a block, resolved
  order agrees with what is displayed.
- `R2` A duplicate object (`AlreadyAdded`), a taken non-empty id (`DuplicateId`), an invalid anchor (`InvalidAnchor`)
  or a missing content (`MissingContent`) is refused without changing the bar; a missing anchor still places by
  fallback where the status says so; `AlreadyAdded` names the existing logical index.
- `R3` `GuiApplication::progressPresenter()` still answers the added presenter, or nullptr when the window is
  absent.
- `R4` The progress cluster's content and timing remain `appfw-progress.md` 2.6; only its registration moved.
- `R5` A role-bearing item appended to a side is ordered deterministically by role value, independent of plugin load
  order (equal roles keep registration order); role-less appended items land at the end and are never moved by that
  ordering.
- `R6` `findItem(id)` returns the item by exact id; `findItem(role)` returns the first match in logical order;
  `None`/empty never match.
- `R7` The stage label shows the live stage, else the task title; a nested chain reads as a breadcrumb; a change of
  message length, percentage value or indeterminate/determinate state never moves the controls before it.
- `R8` `removeItems(provider)` removes exactly the items whose provider equals that non-empty string; it leaves
  other providers and all wrappers untouched.
- `R9` A hidden item remains queryable by id/role and in `numItems()`/`itemAt()`, and reappears at its old position
  when shown again.

### 5.3 Invariants (N#)

- `N1` The bar holds no ownership of wrappers: destroying the bar destroys native item containers only.
- `N2` The framework has one road onto the bar: `addItem()` / `removeItem()` / `removeItems()`.
- `N3` The registered entry list is the single logical order; native widget order mirrors it after every structural
  change.
- `N4` Placement resolution is acyclic: an anchor can only name an item registered earlier on the same side.
- `N5` An empty id takes no part in uniqueness or anchor matching; `None` role never matches a role anchor.
- `N6` A hidden item is not in the native layout but stays in the registered entry list and at its resolved position.
- `N7` A content control is installed in at most one item at a time; replacing an item's content hands the previous
  control back to its wrapper and leaves it installable elsewhere; moving a control out of its current item requires
  replacing it there first, and installing a control still held by another item is a caller contract violation.
- `N8` An entry's position is resolved once at add time; removing another item never re-resolves or reorders the
  remaining entries.
- `N9` An item belongs to at most one bar at a time; adding it to another bar while it is still added is a caller
  contract violation (remove it from the first bar first).

## 6. Caveats and Traps

### 6.1 P1 A wrapper deleted while its item is added

- **How it fails**: deleting the wrapper while the item is added leaves the bar's entry pointing at a freed wrapper;
  its native container may still sit in the bar because the bar's native widget owns it (the wrapper's owns flag was
  cleared at add), and a later query, anchor resolution or removal reads freed memory.
- **How to detect it**: delete an added item wrapper and then call `numItems()`/`findItem()`; ASan.
- **How to prevent it**: `removeItem()`/`removeItems(provider)` first, then delete the item wrapper and content
  wrapper; a plugin unloads through its provider.

### 6.2 P2 Transient messages and left items share one side

- **How it fails**: `showMessage()` draws its text in the same zone the left items occupy, and Qt hides the normal
  (left) widgets while a temporary message shows - so a message replaces the left items for its duration instead of
  sitting beside them.
- **How to detect it**: call `showMessage()` while a foreground operation runs; the cluster disappears until the
  message times out.
- **How to prevent it**: keep transient messages short (`showMessage()` with a timeout); a persistent readout that
  must outlast a message belongs on the right (`StatusBarSide::Right`). The selection cluster (mode button + summary
  readout) deliberately sits together on the left and yields as one unit while a transient message shows.

### 6.3 P3 A product item that fixes its own height

- **How it fails**: a status bar row is as tall as its tallest child; an item with a large fixed height (a full-size
  button) makes the whole bar taller and the progress cluster look off-centre.
- **How to detect it**: add a full-size `QPushButton` content and compare the bar's height with and without it.
- **How to prevent it**: keep item heights at the bar's own (about 18 px in the progress cluster's bar) and let the
  layout centre them; the bar imposes no height of its own.

### 6.4 P4 Changing metadata or side after the add

- **How it fails**: the entry was placed and keyed by the values read at add time; editing `id`/`role`/`side` on the
  item afterwards leaves the bar's lookup, anchors and physical side disagreeing with the object.
- **How to detect it**: change `item->setId()` after add and call `findItem(new_id)`; the entry stays under the old
  id; changing side leaves it on the old zone.
- **How to prevent it**: set all metadata before `addItem()`; move an item with `removeItem()` + change + `addItem()`.
  There is no change notification in v1 (G8). `setContent()` is the one live change: it updates the container
  immediately, because content is not an anchor or lookup key.

### 6.5 P5 Content ownership mix-up

- **How it fails**: a caller deletes the content wrapper while its native widget is installed in the item container,
  installs the same content control in two items, or expects the item wrapper destructor to delete the content
  wrapper; either leaves a dangling wrapper or a double destroy.
- **How to detect it**: delete the content wrapper before removing the item, or install it in a second item and
  inspect both `content()` pointers; ASan or a dead `content()` pointer.
- **How to prevent it**: treat content like `BackstagePage::setBody()`: the container owns the native child, the
  content wrapper stays alive until the item is removed/deleted, and it is returned by replacing it in its previous
  item before another install; delete the item wrapper before the content wrapper.

### 6.6 P6 Anchoring across sides or to a later item

- **How it fails**: an item on the right anchors to an id on the left; the resolver sees no same-side match and
  falls back, while the caller expected a cross-zone relation. Anchoring to an item registered later always falls
  back because resolution is one-directional.
- **How to detect it**: `PlacedByFallback` in the result/log; the item appears at the position `append()` would
  choose for it.
- **How to prevent it**: anchor only within the same side and to already-registered items; use a shared role for
  host-independent ordering and build the host's standard items before plugin contributions.

### 6.7 P7 Forgetting the provider on a plugin contribution

- **How it fails**: a plugin adds items without `setProvider()`, then `unload()` calls `removeItems("")` (which
  matches nothing) or forgets to remove them; the item wrapper outlives the plugin's code.
- **How to detect it**: `removeItems(plugin_id)` returns 0 while `findItem(id)` still resolves after unload.
- **How to prevent it**: set provider to the contributor id for every contributed item and test unload withdrawal.

### 6.8 P8 Splitting one visible cluster across sibling items

- **How it fails**: a cluster's controls are registered as separate `StatusBarItem`s with different sides or
  visibility; the bar places and hides them independently, so other items separate them or they drift to opposite
  ends even though they form one user-facing unit.
- **How to detect it**: one presenter registers more than one item for one cluster; the controls have different
  parent item containers, sides or visibility flags.
- **How to prevent it**: put every control of one cluster inside one content `Control` on one item (`2.3`); choose
  the item's side/role/placement once and let the content own internal layout. `appfw-selection.md` 2.11/P10 is the
  worked example.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Keep `QStatusBar::addPermanentWidget()` / `addWidget()` as the public way onto the bar | Qt types and Qt ownership would be the contract; the framework would keep a second road onto its own surface (`G2`, `G4`, `G7`) | — |
| D2 | Keep raw `Control*` + side + registration order as the whole item model | No semantic anchor, no provider withdrawal, no bar-level visibility and no explicit id distinct from `Control::name()`; a second contributor lands at the wrong end and unload leaks (`G1`, `G4`, `G5`, `G9`) | `../decisions/ADR-2026-12-27-status-bar-items-are-registered-placement-nodes.md` |
| D3 | A numeric priority only | Cannot express "before/after this role or id", and inserting a standard item renumbers every priority (`G4`, `G9`) | `../decisions/ADR-2026-12-27-status-bar-items-are-registered-placement-nodes.md` |
| D4 | A terminal/pinned policy or a user-customisable persisted layout now | No consumer for either today; user visibility/reordering and overflow wait for their trigger in the backlog (`G8`) | `../decisions/ADR-2026-12-27-status-bar-items-are-registered-placement-nodes.md` |
| D5 | A status-bar command vocabulary / automatic `CommandBinding` on every item | The bar is presentation; commands are a separate capability and command-toggle tools have no consumer yet (`G2`, `G8`) | `../decisions/ADR-2026-12-27-status-bar-items-are-registered-placement-nodes.md` |
| D6 | A hand-written stylesheet per theme | Two colour tables to keep in step with the system theme, while the palette already names every colour used (`G6`, `G10`) | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | Items register on two sides in logical order, are found by id/role, duplicates/refusals leave the bar unchanged, and removal hands the container back; item add/hide/show/remove never changes the fixed row height and content stays vertically centred | `GuiTest.StatusBar_PlacesItemsBySideAndHandsThemBack`, `GuiTest.StatusBar_ItemChangesKeepHeightAndRowAlignmentStable` (ownership/placement family; extended with the item API) |
| T2 | The application hosts the progress cluster as a registered left-side item with `appfw.statusbar.progress`, `Activity`, `appfw`, and `progressPresenter()` answers it | `GuiTest.StatusBar_HostsProgressClusterAsRegisteredItem` (extended `ProgressPresenterTest.*` cover the presenter itself) |
| T3 | The slim track precedes the fixed-width percentage readout, cancel control, badge and message; indeterminate progress reserves the percentage cell blank; a change of message length, percentage value or indeterminate/determinate state does not move the cancel control; cancel is a glyph icon with tooltip and the badge carries an icon plus count | `ProgressPresenterTest.PutsTheStageAfterTheBar`, `ProgressPresenterTest.AHostThatStartsANewScaleShowsBusyAgain`, `ProgressPresenterTest.CancelButtonRequestsStop`, `ProgressPresenterTest.BackgroundBadgeReportsItsActivation`; existing presenter cases (`ShowsBarForActiveHostAndHidesAfter`, `NamesANestedHostByItsTitleUntilItReportsAStage`, `WaitingHostDoesNotShowTheBarAndResumesAfterTheDelay`) stay green |
| T4 | Placement resolves append role order, before/after id and role on one side, fallback at the item's `append()` position, `AlreadyAdded` returning its index, `MissingContent`/invalid/duplicate refusal, and fixed order after removals | `GuiTest.StatusBar_PlacementResolvesRolesAndAnchorsWithinOneSide` |
| T5 | A role-bearing appended item sorts by role value on both sides; role-less appended items land at the end and are never moved | `GuiTest.StatusBar_RoleOrderIsLoadOrderIndependent` |
| T6 | `findItem(id/role)`, `setItemVisible`/`isItemVisible` (default visible; unadded ignored/false), `removeItem`, `removeItems(provider)` behave as specified; hidden items stay queryable, anchorable and at their order and both removals restore wrapper ownership | `GuiTest.StatusBar_QueriesVisibilityAndWithdrawsByProvider` |
| T7 | `StatusBarItem` content ownership, null/self/no-native refusal, 6 px horizontal padding and replacement follow the body rule; installed/replaced content is shown in a shown item and centred in the fixed row; no-content add returns `MissingContent`; the item container is parented and destroyed with the bar, wrappers stay alive and removable | `GuiTest.StatusBar_ItemOwnsContainerAndBorrowsContent`, `GuiTest.StatusBar_ItemChangesKeepHeightAndRowAlignmentStable` |

## 9. Status and Evolution

### 9.1 Current status

Landed: two zones with registered `StatusBarItem` entries, metadata roles/sides/providers, placement resolution
(`append`, before/after id/role with fallback and fixed refusals), logical-order queries, bar-level visibility and
provider withdrawal (`F4`-`F6`); the framework progress cluster is the registered left-side
`appfw.statusbar.progress` item, laid out (slim track, fixed-width percentage, glyph cancel, icon+count badge,
elided message) and restyled; `showMessage()` honours its timeout, the size grip is disabled, the row height is
fixed from the font metrics, item cells carry horizontal padding and vertical centring, and the hairline separator
is in place. `GuiApplication` owns the progress item and presenter wrappers until after the main window and status
bar are destroyed. The old raw `Control*` item API is gone; the header comments in `ProgressPresenter.hpp` and
`StatusBar.hpp` describe the left-side item registration.

### 9.2 Known gaps and backlog

- User-visible customisation (show/hide per item, right-click menu, persisted layout), overflow/grouping for many
  right-side tools, command-backed toggle items and selection-domain command entry are open items with triggers in
  `../backlog/appfw-status-bar.md` and `../backlog/appfw-selection.md`.
- No layout persistence: the bar has no user-reorderable items, so there is nothing to persist yet.
- No context-dependent item binding on the bar itself: an item's content decides its own visibility/enablement from
  its state owner (for example the selection presenter hides its single item when neither selection ability supplies
  content).

### 9.3 Compatibility and migration

- This redesign replaces the raw `addItem(Control*, StatusBarSide)`, `removeItem(Control*)`, `findItem(name)`,
  `itemAt(index)->Control*` forms with the item-based forms above; `showMessage()` keeps its signature. Existing
  callers migrate:
  - framework progress: wrap `ProgressPresenter` in a `StatusBarItem` with id `appfw.statusbar.progress`, role
    `Activity`, side `Left`, provider `appfw`, install the presenter with `setContent()` and register with
    `append()`; `GuiApplication` owns both wrappers and releases them after the bar no longer holds the item;
  - tests and products: create a `StatusBarItem`, set id/role/side/provider and content, register through
    `addItem(item, placement)`; unload with `removeItems(provider)` before deleting wrappers.
- `Control::name()` no longer names a status item; item ids are ASCII and not translated. `addItem()` now throws on a
  null item (as the placement overloads of the ribbon/Backstage require) and refuses an item without content with
  `MissingContent` instead of accepting an arbitrary widget.
- The new registration API and the placed order are a plugin ABI change; it landed as
  `VN_APPFW_PLUGIN_ABI_VERSION` 53u together with the selection-domain ability and current-view event. The current
  plugin ABI is 55u after `SelectionDomainOption` gained its optional `Icon` (54u) and `SelectionSummary` was added
  (55u, `appfw-selection.md` 9.3); the status bar API itself is unchanged since 53u. `StatusBarSide` keeps its values (`Left`/`Right`) and lives in `Gui.hpp`
  beside the new `StatusBarItemRole`; `StatusBarItem.hpp` and `StatusBarPlacement.hpp` sit beside `StatusBar.hpp`,
  which includes both.
- `ProgressPresenter` keeps its type, accessor and layout; its header comment matches the framework's left-side
  registration.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/gui/StatusBar.hpp`, `StatusBarItem.hpp`, `StatusBarPlacement.hpp`
- `src/fw/appfw/src/gui/StatusBar.cpp`, `StatusBarItem.cpp`
- `src/fw/appfw/sdk/vine/appfw/gui/ProgressPresenter.hpp`
- `src/fw/appfw/src/gui/ProgressPresenter.cpp`
- `src/fw/appfw/src/gui/GuiApplication.cpp`
- `tests/test_gui/test_gui.cpp`
- Precedent: `src/fw/appfw/sdk/vine/appfw/gui/RibbonPlacement.hpp`, `src/fw/appfw/src/gui/RibbonBar.cpp`,
  `src/fw/appfw/sdk/vine/appfw/gui/BackstagePlacement.hpp`, `src/fw/appfw/sdk/vine/appfw/gui/Backstage.hpp`,
  `src/fw/appfw/src/gui/Backstage.cpp`

### 10.2 Documents and ADRs

- `appfw-progress.md` (the registry and the presenters)
- `appfw-ribbon.md` (the placement vocabulary this page mirrors)
- `appfw-backstage.md` (page visibility, provider withdrawal and the body ownership rule)
- `appfw-selection.md` (the selection-domain view ability and its status-bar presenter)
- `apps-product-template.md` 2.11 (the product contribution row added for status-bar items)
- `../decisions/ADR-2026-12-27-status-bar-items-are-registered-placement-nodes.md`
- `../backlog/appfw-status-bar.md`

### 10.3 External Sources

- Qt `QStatusBar` documentation: left normal widgets and permanent right-side widgets, insertion order and
  ownership by parenting.
- AutoCAD status bar: right-side compact toggle tools with checked state, tooltips and a customisation/overflow
  menu - the shape the placement/role model leaves room for, with user customisation still a trigger-gated backlog
  item.
- SolidWorks / Onshape selection-filter areas and Blender's per-editor selection mode: the consumer evidence that a
  per-view selection-domain picker belongs beside the picture and follows the current view, not a global bar state.
