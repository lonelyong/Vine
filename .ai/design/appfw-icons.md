# appfw icons (`Icon` / `SvgIconEngine` / `IconOptions`)

> **Status**: current
> **Last verified**: 2026-12-30
> **Scope**: the Qt-free public `Icon` bridge, the private vector SVG icon engine behind SVG icons and application marks, and the fitting options (`IconOptions`) that keep icons sharp at every requested size and device pixel ratio.
> **Sources**: `src/fw/appfw/sdk/vine/appfw/gui/Icon.hpp`, `src/fw/appfw/src/gui/Icon.cpp`, `src/fw/appfw/src/gui/SvgIconEngine.hpp`, `src/fw/appfw/src/gui/SvgIconEngine.cpp`, `src/fw/appfw/src/gui/ApplicationMark.cpp`, `src/fw/appfw/src/gui/BootSplash.cpp`, `src/fw/appfw/src/gui/PluginManagerDialog.cpp`; cases in `tests/test_gui/IconTest.cpp`, `tests/test_gui/MainWindowTest.cpp`, `tests/test_gui/CommandItemsTest.cpp`.
> **Backlog**: `../backlog/appfw-app-info.md`

## 1. Overview

### 1.1 Problem and background

`Icon::fromSvg()` used to render the inline SVG once into a fixed 64 x 64 `QPixmap` and wrap that bitmap in a `QIcon`; every
widget that asked for a different size or a HiDPI scale got a scaled bitmap. Independently, `BootSplash` and
`PluginManagerDialog` each built their own `QSvgRenderer` and `QPainter`, so antialiasing, device-pixel-ratio handling and
aspect fit were stated in three places and could drift. A vector icon also had no way to state an optical margin that scales
with the icon slot.

### 1.2 Goals

- One private vector `QIconEngine` behind every framework SVG icon, whether the SVG comes from markup or from a path/resource,
  so `QIcon` keeps its vector behaviour: each requested size and device pixel ratio is rasterized from the source.
- One place owns antialiasing, aspect-preserving fit, margin, cloning and thread-safe rendering.
- A public fitting option (`IconOptions::margin`) with a size-independent unit, extensible without adding more overloads later.
- The public `Icon` header stays Qt-free and additive: existing symbols and ABI stay valid.

### 1.3 Non-goals

- Not an icon-theme lookup or a recolouring engine: `Mode` and `State` keep the SVG's own paints, matching the stock Qt SVG
  engine used before.
- Not executable `.ico` generation: that stays in `tools/vnicon` for the Windows icon resource.
- Not a public Qt `QIconEngine` API: callers use `Icon` and `IconOptions`, and the engine stays private to appfw.

### 1.4 One-paragraph conclusion

`Icon` remains the framework's only Qt-free bridge to `QIcon`, while `detail::SvgIconEngine` is the one private vector engine
behind inline SVG, SVG path icons and the application marks. It rasterizes at each request with antialiasing,
aspect-preserving fit and an optional margin expressed as a fraction of the icon square, so the same icon stays sharp from a
16 px ribbon mark to a 256 px window icon.

## 2. Design Points

### 2.1 One vector engine behind every SVG icon (G1, G6)

- **What**: `detail::SvgIconEngine` stores the SVG bytes, constructs a `QSvgRenderer`, and implements `paint()`,
  `pixmap()`, `scaledPixmap()`, `actualSize()`, `clone()`, `key()`, `iconName()` and `isNull()`. `Icon::fromSvg()`,
  `Icon(path)` and `detail::loadMark()` share `loadIconFromPath()` for the one path-to-icon rule, and `BootSplash`
  and `PluginManagerDialog` reach the same engine through the private factories in `SvgIconEngine.hpp`.
- **Why**: the 64 px pre-rasterized bitmap lost vector sharpness, and three independent renderer blocks duplicated the
  antialiasing/fit rules; one engine makes those rules hold for every SVG icon (`G1`, `G6`).
- **Boundary**: raster images and non-SVG paths still go through `QIcon(path)`; the engine owns only SVG sources and owns no
  policy about which path or markup a product declares.

### 2.2 Rendering follows the requested size and device pixel ratio (G4, G11)

- **What**: `paint()` draws the renderer into the target rect, `scaledPixmap()` creates a physical `size * scale` pixmap with
  `devicePixelRatio = scale`, and `QIcon::pixmap()` therefore gets a freshly rasterized image at the requested scale instead
  of an upscaled fixed bitmap. Pixmaps with a physical edge up to 64 px render at 4x and downsample smoothly first,
  giving small taskbar/title-bar icons the same coverage as `tools/vnicon`. Every render sets `Antialiasing`,
  `SmoothPixmapTransform` and `Qt::KeepAspectRatio`; `paint()` wraps the painter in `QPainterStateGuard` so the
  caller's hints and state are restored. A mutex serializes the non-const `QSvgRenderer::render` call across `QIcon`
  copies that share an engine.
- **Why**: a QIcon is asked for 16, 24, 32, 64, 256 px and for 1x/2x displays; re-rasterizing from the vector is the only
  way to keep edges crisp and the icon's aspect ratio correct (`G4`, `G11`).
- **Boundary**: `Mode`/`State` are accepted and drawn identically to the stock `QSvgIconEngine` (the SVG paints are kept);
  no theme-tinting or SVG editing is mixed into the engine.

### 2.3 Margin is a fraction of the icon square (G4, G9)

- **What**: `IconOptions::margin` is the transparent inset per edge as a fraction of the icon square side in `[0, 0.5)`;
  `0.1` leaves 10 % on each side. The engine computes the inset from the logical target bounds before rendering, so the
  margin scales with the requested size. A value outside the range makes the factory answer a null icon rather than silently
  clamping it.
- **Why**: a pixel margin would be wrong at another icon size and blur the vector contract; a fraction is one value from a
  16 px button to a 256 px logo. `IconOptions` is a value type with an equality operator, so future fitting options can be
  added without multiplying `fromSvg` overloads (`G4`, `G9`).
- **Boundary**: the engine only insets the drawing rect; layout padding around a widget remains the widget's business.

### 2.4 Public API stays Qt-free and additive (G4, G10)

- **What**: `Icon` keeps its Pimpl and its existing constructor/assignment/`value()`/`isNull()`/`operator QIcon` surface;
  `Icon::fromSvg(const String&)` keeps its symbol and delegates to `fromSvg(svg, IconOptions{})`, while
  `Icon::fromSvg(const String&, const IconOptions&)` is a new additive overload. `Icon(const String& path)` routes `.svg`
  paths and Qt resources through the same engine, preserving vector rendering for every existing caller.
- **Why**: plugins and products link `Icon` across the ABI boundary and must not include Qt types in the header; keeping the
  old entry point and adding one overload avoids a source/ABI break while making options available (`G4`, `G10`).
- **Boundary**: `IconOptions` is a plain public value type; no `QIconEngine` or Qt header enters the SDK. The engine header
  and factories live under `src/fw/appfw/src/gui/` as private implementation details.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Vector inline SVG icons | `Icon::fromSvg(svg)` keeps the SVG source and re-rasterizes at every requested size and DPR with antialiasing and aspect-preserving fit | landed |
| F2 | Configurable SVG margin | `Icon::fromSvg(svg, IconOptions{ margin })` scales the transparent inset with the icon slot; invalid values answer a null icon | landed |
| F3 | Shared SVG source handling | SVG path/resource icons, application marks, startup-frame logos and plugin icons all use the same private engine | landed |

### 3.2 F1 Vector inline SVG icons

- **Behaviour**: `Icon::fromSvg(svg)` returns a non-null vector icon for valid markup and a null icon for empty or
  unparseable SVG; `QIcon::pixmap(size)`, `QIcon::pixmap(size, dpr)` and `QIcon::paint()` draw the SVG freshly at that
  request with antialiasing, preserving the SVG's aspect ratio inside the square slot.
- **Constraints** (C1, C2): the engine stores the SVG bytes and never caches one raster size; `paint()` restores the
  caller's painter state.
- **Requirements** (R1): every SVG icon path in appfw goes through `SvgIconEngine`, including `Icon(path)` for `.svg` and the
  application-mark loader.
- **Acceptance** (T1): `IconTest.InlineSvgIconKeepsVectorRenderingAtRequestedSizeAndDevicePixelRatio`,
  `IconTest.NonSquareSvgArtworkIsAspectFitIntoTheSquareSlot`, `IconTest.InvalidInlineSvgStillAnswersANullIcon`,
  `CommandItemsTest.AnInlineSvgIconRendersOrAnswersNullWhenUnusable`.
- **Caveats** (N1): `QIcon::Mode`/`State` do not recolour the artwork; callers relying on disabled tinting should use a
  widget-level effect rather than expecting the SVG engine to rewrite colours.

### 3.3 F2 Configurable SVG margin

- **Behaviour**: `IconOptions::margin` insets every edge of the render target by `margin * min(width, height)`; the same
  fraction scales across sizes and then the SVG is aspect-fit into the remaining square. `0` is full bleed; `0.5`, negative
  values and non-finite values answer a null icon.
- **Constraints** (C3): margin is a fraction in `[0, 0.5)`, not a pixel count; the option value is compared by value.
- **Requirements** (R2): a margin must be applied before aspect fitting, and the rendered pixmap's DPR must still reflect the
  requested device pixel ratio.
- **Acceptance** (T2): `IconTest.IconMarginScalesWithTheRequestedSize`, `IconTest.InvalidMarginAnswersANullIcon`,
  `IconTest.PaintHonoursTheMarginAndRestoresTheCallerPainterState`.
- **Caveats** (N2): margin is not a replacement for widget layout padding; it is for the artwork's own optical inset inside
  its icon slot.

### 3.4 F3 Shared SVG source handling

- **Behaviour**: `Icon(path)` detects `.svg` case-insensitively, reads the file or Qt resource through `loadSvgIcon()` and
  attaches the path as the icon name; `ApplicationMark`, `BootSplash` and `PluginManagerDialog` call the same private
  factories for their SVG marks and icons.
- **Constraints** (C1): unreadable or invalid SVG paths answer a null `QIcon`, leaving existing fallbacks intact.
- **Requirements** (R1): no second `QSvgRenderer`/`QPainter` rasterization block is added in appfw for an icon.
- **Acceptance** (T3): `IconTest.SvgPathIconUsesTheSameVectorRendering`,
  `MainWindowTest.TheTitleBarMarkUsesTheNativeSmallIconSize`.
- **Caveats** (N1): non-SVG files and theme lookups are still delegated to Qt's `QIcon(path)`.

## 4. Public Interface

### 4.1 `Icon` and `IconOptions` (`vine/appfw/gui/Icon.hpp`)

| Interface | Contract | Notes |
|---|---|---|
| `IconOptions` | `double margin{0.0}` is the inset per edge as a fraction of the icon square in `[0, 0.5)`; `operator==` compares it by value | extensible fitting value type |
| `Icon::fromSvg(const String&)` | vector icon from inline SVG; null when empty or unparseable | delegates to the options overload with `margin = 0` |
| `Icon::fromSvg(const String&, const IconOptions&)` | vector icon from inline SVG with explicit fitting options; null on unusable SVG or invalid options | additive overload |
| `Icon(const String&)` | SVG path/resource keeps vector rendering through the shared engine; non-SVG delegates to `QIcon` | existing signature preserved |
| `Icon::value()` / `Icon::isNull()` / `Icon::operator QIcon()` | Qt-free read/copy/convert surface over the private `QIcon` | unchanged |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- C1: the public `Icon` header includes no Qt headers; `QIcon` remains forward-declared only.
- C2: SVG sources are held as source bytes and rasterized per request; no fixed-size bitmap cache replaces the vector.
- C3: `IconOptions::margin` is a fraction of the icon square in `[0, 0.5)`, never a fixed pixel inset.
- C4: rendering is antialiased, aspect-preserving and restores the caller's `QPainter` state.

### 5.2 Requirements (R#)

- R1: every framework SVG icon source (inline, path/resource, mark, splash logo, plugin icon) reaches the one private engine or its factories.
- R2: margin is applied in logical target coordinates before the SVG is aspect-fit, and the pixmap DPR follows the requested scale.
- R3: an invalid margin or SVG answers a null icon instead of clamping or throwing.
- R4: copying an `Icon`/`QIcon` keeps independent renderer clones and thread-safe rendering.

### 5.3 Invariants (N#)

- N1: `QIcon::Mode` and `QIcon::State` never change the SVG's paint colours; matches the stock SVG engine's rendering.
- N2: the visible margin of an icon is the sum of the widget's own layout padding and the engine's fraction inset; neither
  path writes the other's fact.

## 6. Caveats and Traps

### 6.1 A margin typed as pixels

- How it fails: passing `4` for a 256-unit mark reads as 400 % of its edge and returns a null icon instead of the expected
  inset.
- How to detect it: the icon is null or has far less ink than expected.
- How to prevent it: use a fraction in `[0, 0.5)` (`0.1` for 10 % per edge); the range is checked at construction and
  documented on `IconOptions::margin`.

### 6.2 Engine copies share the renderer through `QIcon` copies

- How it fails: concurrent painting of copied icons calls the non-const `QSvgRenderer::render()` on one shared engine.
- How to detect it: flaky crashes or corrupted pixels under concurrent painting.
- How to prevent it: `SvgIconEngine::clone()` constructs an engine with its own renderer and mutex; the shared engine's
  render call is guarded by the mutex.

## 7. Rejected Options

- D1: rasterize the SVG once at a fixed size and scale the pixmap (`G1`, `G10`) - lost vector sharpness at other sizes and DPRs.
- D2: expose a public `QIconEngine` or Qt types from `Icon` (`G2`, `G4`) - breaks the Qt-free SDK bridge and ABI boundary.
- D3: store margin in pixels (`G4`) - does not scale across icon slots; a fractional inset does.
- D4: add one overload per future fitting option (`G8`, `G9`) - the `IconOptions` value keeps the API extensible without
  multiplying symbols.

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | Inline SVG icons stay vector-sharp across requested sizes and DPR and keep aspect ratio | `IconTest.InlineSvgIconKeepsVectorRenderingAtRequestedSizeAndDevicePixelRatio`, `IconTest.NonSquareSvgArtworkIsAspectFitIntoTheSquareSlot`, `IconTest.InvalidInlineSvgStillAnswersANullIcon`, `CommandItemsTest.AnInlineSvgIconRendersOrAnswersNullWhenUnusable` |
| T2 | Margin scales with the requested icon size; invalid values answer null; paint keeps the margin and caller state | `IconTest.IconMarginScalesWithTheRequestedSize`, `IconTest.InvalidMarginAnswersANullIcon`, `IconTest.PaintHonoursTheMarginAndRestoresTheCallerPainterState` |
| T3 | SVG path icons and the title mark use the same vector engine with the 16 px title slot | `IconTest.SvgPathIconUsesTheSameVectorRendering`, `MainWindowTest.TheTitleBarMarkUsesTheNativeSmallIconSize` |

## 9. Status and Evolution

- **Current status**: implemented in `Icon`, `SvgIconEngine` and the appfw call sites above; `check_icons` and the GUI suite
  cover the public rules.
- **Known gaps**: SVG `Mode`/`State` recolouring is not implemented; a path-based SVG icon has no public per-icon margin
  option yet (only `Icon::fromSvg` exposes `IconOptions`).
- **Evolution**: future fitting options are fields of `IconOptions`; a new source kind or engine hook is added inside
  `SvgIconEngine` without changing `Icon`'s Qt-free signature.

## 10. References

- `src/fw/appfw/sdk/vine/appfw/gui/Icon.hpp`, `src/fw/appfw/src/gui/Icon.cpp`
- `src/fw/appfw/src/gui/SvgIconEngine.hpp`, `src/fw/appfw/src/gui/SvgIconEngine.cpp`
- `src/fw/appfw/src/gui/ApplicationMark.cpp`, `src/fw/appfw/src/gui/BootSplash.cpp`, `src/fw/appfw/src/gui/PluginManagerDialog.cpp`
- `appfw-app-info.md` 2.5, `apps-product-template.md` 2.2
