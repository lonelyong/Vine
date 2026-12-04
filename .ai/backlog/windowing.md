# window backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The module's current design is `../design/windowing-design.md`; the ownership rule for a window (who may
create one, and what a handle carries) is stated there in 2.5-2.7 and is not built yet.

## 1. Actionable Now (No Trigger)

Empty.

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| W2 | Window creation by the module's platform half | An owning `Window` (create / destroy / resize) plus `createWindow()` in `windowing`; one file per OS under `src/` implements it (`WindowX11`, `WindowWin32`, Cocoa a placeholder), chosen by CMake - no plugin and no registry (`ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md`); the handle it hands over carries its platform API (`windowing-design.md` 2.7), and `C5` / `N1` keep the link line free of platform libraries. `DevicePresentation::Probe` - today a window owned by the Vulkan backend - then asks this factory instead | a host that has no window of its own needs to render (today only the vk backend's `Probe` mode answers that, inside the backend), or a second render backend has to present into a window | `../design/windowing-design.md` 2.5 / 2.6 / 6.4; `../research/windowing-2026-12-04-window-creation.md` |
