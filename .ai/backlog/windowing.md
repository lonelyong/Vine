# window backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The module's design is `../design/windowing-design.md`. The window contract and its platform half are built (X11 and
Win32 create, Cocoa refuses with a sentence); what remains open is where that window replaces the one a render backend
still makes for itself, and the input a created window has not learned to report.

## 1. Actionable Now (No Trigger)

| # | Item | What | Source |
|---|---|---|---|
| W2 | A device presents through a module-created window | `DevicePresentation::Probe` asks `windowing::createWindow()` instead of `WindowSystem::openOwnWindow()` (the window lives in the device and is pumped at frame start), and `DeviceDesc::native_handle` / `WindowPresentTarget::setWindowHandle` take a `NativeWindowHandle`, so a backend refuses an API it cannot create a surface for. The backend's `WindowSystem` keeps surface creation only | `../design/windowing-design.md` 2.5 / 2.6 / 2.7 / 6.4 / 6.5; `ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md` |

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| W3 | Input of a window the module created | `KeyEvent` / `MouseEvent` / `ScrollEvent` mapped by each platform half into the module's values (an X11 KeySym table, a Win32 `VK_*` table) and delivered by `processEvents()` | a consumer of a created window needs input - today a `Probe` window ignores it and the GUI host maps its own | `../design/windowing-design.md` 1.3, 9.2 |
