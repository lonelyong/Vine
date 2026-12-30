# application identity and application info (AppConfig / AppInfo)

> **Status**: current
> **Last verified**: 2026-12-30
> **Scope**: who owns the application name / version / description / copyright / licence / links / credits / application mark, and how they are read; where the window title, the window icon and the "about" page get their values.
> It excludes generating the version from the build system and the manifest file (see §9.2).
> **Sources**: `src/fw/appfw/sdk/vine/appfw/AppInfo.hpp`, `AppConfig.hpp`, `Application.hpp`, `src/fw/appfw/sdk/vine/appfw/gui/AboutPanel.hpp`, `src/fw/appfw/src/gui/GuiApplication.cpp`; cases in `tests/test_gui/test_gui.cpp` and `tests/test_gui_background/AppMarkTest.cpp`.
> **Backlog**: `../backlog/appfw-app-info.md`

## 1. Overview

### 1.1 Problem and background

About information used to be scattered over three places: four strings in `AboutCommand`, written out again in `AppShellUi`'s about page, and the `MainWindow` title
hard-coded to `"Vine"`; while the build system had already declared the version in `project(VERSION ...)`. `AboutDialog` and `AboutPanel` each had their own
`setName/setVersion/...` — one thing with two sources.

### 1.2 Goals

One declaration, one owner, and several consumers that only read. The application identity (the process name) and the about content must not disagree.

### 1.3 Non-goals

- Not generating the version from the build system (`project()` → a generated header), and not reading a manifest file — see §9.2 and the backlog.
- Not doing licence compliance, an installer or update checks.

### 1.4 One-paragraph conclusion

**Application information is one read-only application-level value, `AppInfo`: the host declares it once in `AppConfig::info`, `Application::appInfo()` holds it, and
`AboutPanel` / `AboutDialog` / the window title only render it.**

## 2. Design Points

### 2.1 `AppInfo` is a value held by `Application` (G1, G4)

- What it is: pure data (no Qt, no I/O), handed to the constructor with `AppConfig`, and `Application::appInfo()` returns a `const AppInfo&`.
- Why: it describes the application this process stands for, and its lifetime is `Application`'s; as a value there is no singleton, so the test "one process runs two
  applications" still holds (G11).
- Boundary: an icon is a path (the reader resolves it), and `AppInfo` knows nothing about `Icon` / `QIcon`.

### 2.2 An empty `name` falls back to `AppConfig::name` (G4)

- What it is: when `AppConfig::info.name` is empty, `Application` fills it from `AppConfig::name`; only when both are empty does the framework's fallback name apply.
- Why: the process identity (`QCoreApplication::applicationName`, the data / config directories) and the about content must come from one source, or changing one and
  forgetting the other makes them drift.
- Boundary: an explicit `info.name` wins (an OEM variant).

### 2.3 The panel renders, it does not store (G7)

- What it is: `AboutPanel` has one `setAppInfo()` (plus `appInfo()` to read back) and reads `Application::appInfo()` in its constructor by default; `AboutDialog` is a
  thin shell around it.
- Why: two sets of fields, "the panel's" and "the application's", make every host carry the same strings a second time — which is exactly what happened before the
  refactor.
- Boundary: `setAppInfo()` still exists and may override (a second identity), but it is not the normal path; setting it again replaces the whole thing (no fact, link or
  credit from the previous one survives).

### 2.4 The title and the about page read the same thing (G6)

- What it is: `MainWindow`'s application title comes from `Application::appInfo().name` (falling back to the framework name when there is no application); the document host composes the current document's title beside it, and no document falls back to the application name alone (`appfw-document-model.md` 2.14).
- Why: the title bar and the about page each writing their own name is the commonest source of inconsistency; one value makes them impossible to diverge. A presented document adds its own `Document::title()` without a second application name.

### 2.5 One mark, one resolver, one fallback (G1, G4)

- What it is: `AppInfo::logo` is the application mark and `AppInfo::logo_dark` its optional dark-background colourway. One
  internal resolver (`src/fw/appfw/src/gui/ApplicationMark`, used by `GuiApplication`, `MainWindow`, `AboutPanel` and
  the startup-frame logo fill) owns the fallback chain: `logo_dark` under the dark theme when readable, then `logo`
  when readable, then the framework's built-in mark (`:/appfw/app-mark.svg` / `:/appfw/app-mark-dark.svg`, compiled
  into the framework library) - so a host that declares no mark still has a window icon, splash logo and about logo
  from the first moment, and an unreadable dark variant falls back to the primary mark instead of leaving the surface
  blank. A declared path that cannot be read is logged once (`Application mark '...' is declared but cannot be read`)
  and then treated as absent.
- Window icon: `GuiApplication` calls `QApplication::setWindowIcon()` at construction, before any window exists, from
  the theme-neutral resolution of the same information (primary `logo`, else the framework's primary mark), so every
  top-level window and dialog inherits it and it matches the theme-neutral executable icon on both light and dark
  taskbars. The application-mark SVGs draw their ink on a compact canvas (about 98 % of the larger dimension, centred),
  so the framework's vector SVG icon engine (`appfw-icons.md`) renders full-size window/taskbar icons at the requested
  size and DPR directly and the executable `.ico` generated by `tools/vnicon` matches that fill. On Windows the main
  window receives native `WM_SETICON` icons from `detail::applyNativeWindowIcon` (refreshed on `screenChanged`): a
  256 px `ICON_BIG` for Alt+Tab/task view and a DPI-scaled small `ICON_SMALL` matching the taskbar/title-bar slot,
  because Qt 6.10 sizes its own HICON from `GetSystemMetrics(SM_CXICON)` and the shell downscales a single 256 px HICON
  poorly at small sizes. In-app identity surfaces (the ribbon title mark at 16 px inside SARibbon's 1 px padding per side, the
  about page's 48 px logo label, the startup frame's 64 px logo box) resolve the themed variant; the title mark and
  the about page re-resolve on `theme_changed`. The ribbon title icon widget's layout and paint honour the configured
  16 px icon size instead of scaling the widget up to the title-bar height (the vendored SARibbon previously used
  `QSize::scale` to fill the band, which made `setIconSize` ineffective). Each pixel surface asks for the mark at its
  own device pixel ratio (the about label renders at its widget ratio, the startup frame renders its SVG logo at the
  screen's), so the vector artwork stays sharp on a scaled display.
- Why: the window icon, taskbar icon, splash logo, about logo, ribbon mark and executable icon are one identity fact;
  one resolver keeps their fallback behaviour from diverging, and a mistyped resource path becomes a log line rather
  than a silently missing mark.
- Boundary: `AppInfo` still carries only paths (no Qt type, no I/O); the framework default mark is framework artwork,
  not a plugin resource, so the frame's logo never depends on plugin load order. The executable icon itself is a
  build-time resource compiled from the primary artwork (`gui/res/app.rc` + `<id>.ico`, generated by `tools/vnicon`),
  not a runtime concern of `Application`.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Application information | `AppInfo` + `AppConfig::info` + `Application::appInfo()` | landed |
| F2 | The about panel | `AboutPanel::setAppInfo()`; reads the application info by default | landed |
| F3 | The about dialog | `AboutDialog`, a thin shell around the same panel | landed |
| F4 | The window title | takes `appInfo().name` as the application title and lets the document host add the current document title | landed |
| F5 | The version comes from the build system | `project()` → a generated header | not done, see the backlog |
| F6 | The manifest file / generated third-party credits | `appinfo.json` → generated at build time | not done, see the backlog |

### 3.1.1 F1 Application information

- **Behaviour**: `AppInfo` carries name / version / description / copyright / license / homepage / issues_url / credits / logo / logo_dark / build_facts / links; `Application`
  copies `AppConfig::info` at construction and fills in an empty name. `GuiApplication` installs the resolved primary mark (or the framework's built-in mark)
  as the window icon and uses the resolved themed mark (or the framework's dark-background colourway) as the default startup-frame logo.
- **Constraints** (C1): a value, holding no Qt type and doing no I/O.
- **Acceptance** (T1): `AboutDialog_ShowsTheApplicationInfo` (it takes the application info by default and the name falls back to `AppConfig::name`); `AppMarkTest.WindowIconAndSplashLogoUseTheApplicationMarkAndItsThemeVariant` (window icon + splash fallback and theme variant), `AppMarkTest.FrameworkDefaultMarkServesAnIdentityWithNoMark` (no declared mark still resolves) and `AppMarkTest.UnreadableDarkVariantFallsBackToThePrimaryMark`.

### 3.1.2 F2/F3 The panel and the dialog

- **Behaviour**: the panel lays the information out as "an identity row (logo / name / version / description) + a separator + the fact rows + the links + the credits
  block + the copyright line"; the dialog puts the panel in a `QDialog` and shows the same by default. The identity row uses `logo_dark` under the dark theme when declared and follows a live `theme_changed` switch.
- **Constraints** (C2): colours are always `palette(...)` roles; when the fact rows / links / credits are empty their region is hidden and the separator with it.
- **Acceptance** (T2): `AboutPanel_ShowsTheApplicationInfo` (including "swapping in another info leaves no old detail behind"); `AboutPanel_FollowsTheThemeWithTheDarkLogoVariant` (primary/dark logo switch and back).

### 3.1.3 F4 The window title

- **Behaviour**: `MainWindow`'s title = `appInfo().name` when no document is presented, and `<document title> — <appInfo().name>` when the document host sets a current document title; `"Vine"` when there is no application.
- **Constraints** (C3): the application half of the title reads `Application::appInfo()` only, never a plugin or the window itself; the document half reads `Document::title()` through the document host, which never invents a name.

## 4. Public Interface

### 4.1 `AppInfo` (appfw, no Qt)

| Interface | Contract | Notes |
|---|---|---|
| `AppInfo` / `AppInfoRow` / `AppInfoLink` | the application metadata values | the full fields are in the header; `logo` is the primary theme-neutral mark (window/taskbar icon, default splash/about logo) and `logo_dark` its optional dark-background colourway |
| `AppConfig::info` | the declaration entry point | an empty name falls back to `AppConfig::name` |
| `Application::appInfo()` | the read entry point | lives as long as the Application |
| `SplashConfig::logo` | optional startup-frame logo override | empty uses `AppInfo::logo` / `logo_dark` for the active theme |

### 4.2 `gui::AboutPanel` / `gui::AboutDialog`

| Interface | Contract | Notes |
|---|---|---|
| `AboutPanel::setAppInfo(const AppInfo&)` | renders this information | a whole replacement |
| `AboutPanel::appInfo()` | reads back what is rendered | including the resolved name |
| `AboutDialog::setAppInfo/appInfo` | the same, forwarded to the inner panel | shows the process' information by default |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- C1: `AppInfo` is pure data, with no Qt type and no I/O.
- C2: about content is coloured only through `palette(...)` roles, so it follows the light and dark themes.
- C3: the application half of the window title reads `Application::appInfo()` only, never a plugin or the window itself; the document half is the current document's `Document::title()`. When neither is readable (or none is declared) every surface uses the framework's built-in mark (`:/appfw/app-mark.svg` / `:/appfw/app-mark-dark.svg`); the window icon always uses the primary framework mark.
- C4: `logo` is the theme-neutral primary mark used for the window/exe icon and as the default light mark; `logo_dark` is used only by in-app identity surfaces under the dark theme (ribbon title mark, about page, startup frame), and an unreadable or empty dark variant falls back to `logo`.

### 5.2 Requirements (R#)

- R1: the application identity (the process name) and the about content come from one source and are never hard-coded separately.
- R2: one piece of information shows the same in the dialog and on the Backstage page.
- R3: building a panel with no application (a headless test) must not crash; it shows nothing or is filled by `setAppInfo()`.
- R4: the about page follows a live light/dark theme switch with the matching `logo` / `logo_dark` variant.
- R5: a panel whose native widget was destroyed before the wrapper (re-parented body) ignores later theme notifications instead of touching deleted widgets.

### 5.3 Invariants (N#)

- N1: `appInfo().name` is non-empty (it is always filled at construction).
- N2: after `setAppInfo()` the screen holds this information only, with nothing left of the previous one.

## 6. Caveats and Traps

### 6.1 The panel's and the host's lifetimes
- How it fails: the panel's `Control` wrapper is released before the page widget, and the host still holds the old pointer after `setBody()`.
- How to detect it: the about page crashes or is blank as soon as it opens.
- How to prevent it: the wrapper outlives the page widget (in `app_shell` it belongs to the process' lifetime), or its creator holds it.

### 6.2 Whether the icon path resolves
- How it fails: `AppInfo::logo` points at some plugin's Qt resource, but the reader resolves it before the resource is registered, or the dark variant names a missing file.
- How to detect it: thhe framework's fallback mark lives in the framework library (`res/marks.qrc`), so it is registered before any plugin loads and the reader never depends on a plugin; a product's own marks are compiled into its GUI executable (`gui/res/app.qrc`). A declared path that cannot be read is logged once and skipped by the resolver (it falls back to `logo`, then to the framework mark) rather than silently blanking the surface
- How to prevent it: treat the mark as optional decoration; an unreadable `logo_dark` falls back to `logo` and an unreadable `logo` falls back to `QApplication::windowIcon()`; compile a product's mark resource into its GUI executable so it is registered before any plugin loads.

### 6.3 A theme callback outliving its native widget
- How it fails: `BackstagePage::setBody()` sets `owns_impl(false)` and the page widget dies with the Backstage while the `AboutPanel` wrapper outlives it (app_shell owns it for the process lifetime); a `theme_changed` callback then dereferences deleted labels.
- How to detect it: switching the theme after a Backstage/About page was destroyed crashes in `AboutPanel::applyContent()`.
- How to prevent it: guard the callback with `impl<QWidget>() != nullptr` (the wrapper's `impl()` turns null when the QObject dies) and disconnect the subscription in the wrapper destructor.

## 7. Rejected Options

| # | Option | Reason | ADR |
|---|---|---|---|
| D1 | reading `appinfo.json` at run time | a new failure mode, while reading it at build time turns the same error into a configure failure (G11) | — |
| D2 | a global `AppInfo::instance()` singleton | conflicts with "one process runs two applications"; `Application` holding it is enough (G1) | — |
| D3 | a field setter set on both the panel and the dialog | two sources of truth, and the host carries the strings every time (G7) | — |
| D4 | putting the about information into `PluginInfo` | it is a property of the **application**; reusing it would make it follow plugin loading (G8) | — |
| D5 | hard-coding the version in the sources | it necessarily drifts from `project()`'s declaration, and a drifting version number is the most expensive kind of error (G10) | — |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
|---|---|---|
| T1 | the dialog takes the application info by default and the name falls back to `AppConfig::name` | `GuiTest.AboutDialog_ShowsTheApplicationInfo` |
| T2 | the panel renders identity / facts / links / credits and leaves nothing behind when the info changes | `GuiTest.AboutPanel_ShowsTheApplicationInfo` |
| T3 | the about panel uses `logo_dark` in the dark theme and follows live switches; an unreadable dark variant falls back to the primary mark | `GuiTest.AboutPanel_FollowsTheThemeWithTheDarkLogoVariant` |
| T4 | the window icon is `AppInfo::logo` and an empty splash logo uses `logo` / `logo_dark` for the active theme | `AppMarkTest.WindowIconAndSplashLogoUseTheApplicationMarkAndItsThemeVariant` |
| T5 | an identity with no declared mark still resolves the framework's built-in mark for the window icon and the splash | `AppMarkTest.FrameworkDefaultMarkServesAnIdentityWithNoMark`, `ProductIdentityTest.UndeclaredMarkLeavesTheFrameworkFallbackToTheReader` |
| T6 | an unreadable `logo_dark` falls back to the primary mark instead of blanking the surface | `AppMarkTest.UnreadableDarkVariantFallsBackToThePrimaryMark`, `GuiTest.AboutPanel_FollowsTheThemeWithTheDarkLogoVariant` |

## 9. Status and Evolution

### 9.1 Current status

F1–F4 are landed: `app_shell`'s "about" page is `setBody(AboutPanel)`, the `about` command opens that page (falling back to the dialog when there is no Backstage),
and `MainWindow`'s application title takes `appInfo().name`, with the document host composing the current document title beside it.

### 9.2 Known gaps / backlog

See `../backlog/appfw-app-info.md`: the version and build facts generated from `project()` (F5), and `appinfo.json` + generated third-party credits (F6).

### 9.3 Compatibility / migration

- `AppConfig` only gains the `info` member; `Application` only gains `appInfo()`.
- `AboutDialog`'s `setAppName/setVersion/setDescription/setCopyright` are removed in favour of `setAppInfo()`; `AboutPanel`'s batch of setters was never published.
- `AppInfo` gains `logo_dark` (an additive field; `logo` keeps its position and meaning as the primary mark). Because `AppInfo` is a public SDK layout, `VN_APPFW_PLUGIN_ABI_VERSION` moves to 60u and every plugin is rebuilt.
- `AppInfo::logo` / `logo_dark` empty now resolve to the framework's built-in mark at read time (previously
  `ProductIdentity` mapped an undeclared mark to the shell's `:/icons/about.svg`, a command glyph owned by a plugin
  that is not loaded yet when `GuiApplication` reads the mark). `ProductIdentity::app_icon` / `app_icon_dark` keep
  their meaning; an identity with neither leaves `AppInfo` empty and the framework mark applies.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/AppInfo.hpp`, `src/fw/appfw/sdk/vine/appfw/gui/AboutPanel.hpp`, `src/fw/appfw/src/gui/AboutDialog.cpp`, `src/apps/vntest/gui/src/main.cpp`
  (where the application is declared).

### 10.2 Documents and ADRs

- `appfw-backstage.md` (the page body), `appfw-startup-splash.md` (the subtitle), `../backlog/appfw-app-info.md`.

### 10.3 External material

- Windows `VERSIONINFO` resources, macOS `Info.plist`, Qt's `QCoreApplication::setApplicationVersion`, VS Code's `package.json` metadata, .NET's
  `AssemblyInformationalVersion`.
