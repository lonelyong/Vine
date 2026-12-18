# The window background before the first paint

> **Status**: living
> **Last verified**: 2026-12-18
> **Scope**: the window background rule: the colour a top-level GUI window's native surface shows from first
> exposure, before Qt's first paint, and its Windows implementation (`WindowBackgroundRule`). It does not cover how the
> theme palette is chosen (`GuiApplication::applyTheme`) or the startup frame (`appfw-startup-splash.md`).
> **Sources**: `src/fw/appfw/sdk/vine/appfw/gui/GuiApplication.hpp`, `src/fw/appfw/sdk/vine/appfw/gui/Window.hpp`,
> `src/fw/appfw/src/gui/WindowBackgroundRule.hpp`, `src/fw/appfw/src/gui/WindowBackgroundRule.cpp`,
> `src/fw/appfw/src/gui/GuiApplication.cpp`, `tests/test_gui_background/WindowBackgroundTest.cpp`.
> **Backlog**: `../backlog/appfw-startup.md`

## 1. Overview

### 1.1 Problem and background

In dark mode a newly opened window showed white first and turned dark when Qt painted. The start-up main window was
reported first, then Command Manager and every other window opened the same way. The white was not the palette's
first frame: the first Qt paint already uses `QPalette::Window` (`#2b2d30` in the dark theme). It was the window
system's blank surface between `ShowWindow` and the first `WM_PAINT`. On Windows a mapped window has no pixels until
its first paint, and Qt's Windows QPA ignores `WM_ERASEBKGND` (returns 1 because its backing store repaints the whole
window later), so the blank surface stayed visible for the whole latency of the first paint. The startup frame's
first-paint wait only covered the main window; a dialog a user opens has the same blank interval.

### 1.2 Goals

- Every top-level window's native surface is in the `QPalette::Window` colour of its palette from first exposure,
  before Qt's first paint, not the platform's blank surface.
- One rule for framework windows and plain Qt dialogs a plugin creates; no per-window opt-in.
- The fill follows the light/dark palette with no colour table, and leaves translucent or self-painted windows alone.

### 1.3 Non-goals

- No change to what Qt paints after the first paint: widget stylesheets and `paintEvent`s still own the content.
- No fill for non-Windows platforms; their window-system map behaviour is not this blank-surface mechanism.
- No fill for top-level `QWindow`-only surfaces; the framework's windows are QWidget-backed and the embedded render
  surface stays hidden until `Presenting` (`appfw-render-surface.md`).

### 1.4 One-paragraph conclusion

The window background rule is an invariant of the native surface, owned by `GuiApplication`: a top-level window's
native surface is in its palette's `QPalette::Window` colour from first exposure, before Qt's first paint, and the
first paint covers the same pixels. `GuiApplication` holds one `WindowBackgroundRule` for the Qt application's
lifetime; on Windows that unit installs a native event filter that answers `WM_ERASEBKGND` with the widget's
`QPalette::Window` colour, sets the result to 1 and consumes the message, skipping translucent and
no-system-background surfaces. Other platforms install no filter.

## 2. Design Points

### 2.1 A window is in its palette background before Qt paints (G1, G6, G10, G11, G12)

- What: `WindowBackgroundRule` (private `gui/WindowBackgroundRule.hpp`, implementation `WindowBackgroundRule.cpp`)
  enforces the rule. `GuiApplication` constructs one right after the `QApplication`, before `initialize()` and
  `createWindows()`, and holds it in `GuiApplicationData::window_background_rule` until the application is destroyed;
  the constructor installs the platform half and the destructor removes it. On Windows, `EraseBackgroundFilter` answers
  `windows_generic_MSG` / `WM_ERASEBKGND` for a top-level `QWidget`: it resolves the widget through
  `QWidget::find(hwnd)`, reads `widget->palette().color(QPalette::Window)`, fills the client rectangle with
  `SetDCBrushColor` + `FillRect` and replies 1. Other platforms construct an inert object and install no filter.
- Why: the first visible pixels come from the platform before Qt paints, so only the platform's erase message can put
  the theme colour there in time; a design that waits for the first paint before showing a window changes focus,
  modality and latency instead of the surface fact (D1, D5). `G6`: the colour is read from the same palette role Qt
  paints, so a light/dark change needs no second table; `G1`: one unit covers every top-level window, framework or
  plugin; `G12`: `WindowBackgroundRule` states the rule and the filter states the platform mechanism; `G11`: a failure
  is observable as the palette colour and the test drives the installed filter directly; `G10`: the cost sits only on
  `WM_ERASEBKGND` (a show/invalidate, not a frame) and is one `FillRect` with no per-window state.
- Boundary: this is only the pre-paint surface. If a widget's stylesheet or `paintEvent` paints another colour, the
  first Qt paint replaces the fill with it; this page does not change that.

### 2.2 Translucent and self-painted surfaces are not filled (G4, G5, G8)

- What: the filter skips `Qt::WA_TranslucentBackground` (the rounded `BootSplash` box) and
  `Qt::WA_NoSystemBackground`, and fills only top-level widgets (`widget->isWindow()`), not child HWNDs or
  QWindow-only surfaces.
- Why: filling a translucent window would make its transparent area opaque, and a no-system-background widget has
  declared that it owns its background; child windows are not windows the user opens. `G4` states the skip rule at
  the filter - the one place that decides an erase.
- Boundary: a top-level `QWindow`-only window is not covered (no such consumer in the framework today; `G8` keeps the
  filter on the QWidget window model).

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | The window background rule | `GuiApplication` holds `WindowBackgroundRule`; on Windows `WM_ERASEBKGND` on a top-level `QWidget` is filled with its `QPalette::Window` colour | landed |

### 3.2 F1 The window background rule

- **Behaviour**: `GuiApplication` holds a `WindowBackgroundRule` for its lifetime; every top-level `QWidget` window
  (framework or plugin, dialog or main window) receives the fill on its `WM_ERASEBKGND` on Windows, and the fill
  equals the widget's `QPalette::Window` colour at erase time, so it follows `GuiApplication::setTheme()` and the
  system palette. The guarantee is stated on `GuiApplication::setTheme()`/`theme()` and `Window::show()`/`exec()`.
- **Constraints**: `C1`, `C2`, `C3`.
- **Requirements**: `R1`, `R2`.
- **Acceptance**: `T1`.
- **Caveats**: `P1`, `P2`.

## 4. Public Interface

No new API: the rule is part of the existing contracts, not a new surface.

| Interface | Contract | Notes |
|---|---|---|
| `GuiApplication::setTheme()` / `theme()` | the applied palette's `QPalette::Window` colour is also every top-level window's native surface background from first exposure, before Qt's first paint (`GuiApplication.hpp`) | unchanged signature |
| `Window::show()` / `exec()` | in a `GuiApplication` the shown window's native surface is in its palette's `QPalette::Window` colour from first exposure, before Qt's first paint (`Window.hpp`) | unchanged signature |

`WindowBackgroundRule` is private to the GUI implementation; it is not an SDK type.

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- `C1` The fill applies only on Windows (`Q_OS_WIN`) and only to top-level `QWidget` windows (`isWindow()`, resolved
  by `QWidget::find()`).
- `C2` A top-level widget with `Qt::WA_TranslucentBackground` or `Qt::WA_NoSystemBackground` is not filled.
- `C3` `WindowBackgroundRule` is constructed after the `QApplication` exists and before `initialize()` /
  `createWindows()` run, and destroyed before that Qt application is destroyed.

### 5.2 Requirements (R#)

- `R1` The fill colour is the widget's `QPalette::Window` colour; no literal colour lives in the filter.
- `R2` The filter consumes only `WM_ERASEBKGND` (`result = 1`) and returns `false` for every other message.

### 5.3 Invariants (N#)

- `N1` One `WindowBackgroundRule` per GUI application (in `GuiApplicationData`), not one per window.
- `N2` The fill changes only the pre-paint surface; the first Qt paint is unchanged.

## 6. Caveats and Traps

### 6.1 P1 A translucent window made opaque

- **How it fails**: a rounded or transparent top-level widget (`BootSplash`) carrying `WA_TranslucentBackground` would
  get an opaque `Window` rectangle behind its transparent corners until paint.
- **How to detect it**: `sendEraseBackground()` on such a widget must leave the memory DC at its sentinel colour
  (`WindowBackgroundTest.TheInstalledFilterFillsTopLevelWidgetsWithTheirWindowColour`).
- **How to prevent it**: keep the attribute check before any fill; a translucent surface carries
  `WA_TranslucentBackground` (the `BootSplash` root does).

### 6.2 P2 A fill colour that disagrees with the first paint

- **How it fails**: a widget whose stylesheet or `paintEvent` paints a background other than `QPalette::Window` shows
  the palette colour before its first paint and then changes to its own colour. The white flash is gone, but the
  colour may differ briefly.
- **How to detect it**: compare the window's pre-paint pixel with its first paint; the test uses a widget palette no
  stylesheet overrides.
- **How to prevent it**: a window whose background is not its palette's Window should set `WA_NoSystemBackground` or
  its own background role; the filter deliberately reads the palette, not the style sheet.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Wait for a window's first paint before showing it / taking the startup frame down | covers only the main window behind the startup frame, needs a deadline whose expiry still exposes the blank surface, and leaves every dialog (Command Manager and others) flashing (`G8`, `G11`) | — |
| D2 | A per-window `nativeEvent` hook on framework windows | cannot cover plain Qt dialogs a plugin creates and repeats an application-wide rule per window class (`G1`, `G5`, `G7`) | — |
| D3 | Set the Win32 window class background brush (`GCLP_HBRBACKGROUND`) | Qt's Windows QPA handles `WM_ERASEBKGND` itself and returns 1 without calling `DefWindowProc`, so the class brush is never used; one class is shared by all Qt windows and cannot follow each widget's palette (`G4`, `G10`) | — |
| D4 | Call `repaint()` right after `show()` | the repaint is the first paint itself; painting takes time, so the blank surface stays on screen for that whole time (`G10`) | — |
| D5 | Show every window layered/transparent and reveal it after its first paint | changes composition and input behaviour for every window and adds a reveal protocol with a never-painted failure path; one `FillRect` on the erase message is the simpler cause fix (`G3`, `G8`) | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | The installed filter consumes `WM_ERASEBKGND` for a top-level widget, fills the DC with that widget's `QPalette::Window` colour, and leaves child widget windows, translucent and `WA_NoSystemBackground` widgets untouched | `WindowBackgroundTest.TheInstalledFilterFillsTopLevelWidgetsWithTheirWindowColour` (`ctest -R test_gui_background`, Windows with `QT_QPA_PLATFORM=windows`; skips elsewhere) |

## 9. Status and Evolution

### 9.1 Current status

Landed 2026-12-18: `GuiApplication` holds the `WindowBackgroundRule` unit; on Windows it installs the native event
filter, and the palette colour it fills is the same `QPalette::Window` the dark and light themes set in
`GuiApplication::applyTheme()`. The rule is stated on `GuiApplication::setTheme()`/`theme()` and `Window::show()`/`exec()`.

### 9.2 Known gaps and backlog

- Top-level `QWindow`-only surfaces are not filled; the framework creates only QWidget-backed windows and the embedded
  render surface stays hidden until `Presenting` (`appfw-render-surface.md`).
- Non-Windows platforms rely on their QPA's own map/paint behaviour; the Windows white blank surface is the one this
  page addresses.

### 9.3 Compatibility and migration

No public API or widget-layout change; no plugin ABI change.

## 10. References

### 10.1 Code

- `src/fw/appfw/src/gui/WindowBackgroundRule.hpp` (the rule unit and its lifetime contract)
- `src/fw/appfw/src/gui/WindowBackgroundRule.cpp` (`EraseBackgroundFilter`, the Windows half)
- `src/fw/appfw/src/gui/GuiApplication.cpp` (constructs the rule unit in the constructor)
- `src/fw/appfw/src/gui/GuiApplicationData.hpp` (`window_background_rule` ownership)
- `src/fw/appfw/sdk/vine/appfw/gui/GuiApplication.hpp` (theme contract)
- `src/fw/appfw/sdk/vine/appfw/gui/Window.hpp` (show/exec contract)
- `tests/test_gui_background/WindowBackgroundTest.cpp`

### 10.2 Docs

- `appfw-startup-splash.md` (the startup frame's first-frame door)
- `appfw-startup-phases.md` (the three startup beats)
- `appfw-render-surface.md` (the hidden render container)
