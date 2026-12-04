# window backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The module's current design is `../design/windowing-design.md`; the ownership rule for a window (who may
create one, and what a handle carries) is stated there in 2.5-2.7 and is not built yet.

## 1. Actionable Now (No Trigger)

Empty.

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| W2 | Window creation as a platform backend | An owning `Window` (create / destroy / resize) plus the factory contract that makes it, both in `windowing`; one `window_backend_<platform>` plugin per platform implements the factory and registers like `gfx_backend_vk` does for `graphics`; the handle it hands over carries its platform API (`windowing-design.md` 2.7). `DevicePresentation::Probe` - today a window owned by the Vulkan backend - then asks this contract instead | a host that has no window of its own needs to render (today only the vk backend's `Probe` mode answers that, inside the backend), or a second render backend has to present into a window | `../design/windowing-design.md` 2.5 / 2.6 / 6.4; `../research/windowing-2026-12-04-window-backend.md` |
