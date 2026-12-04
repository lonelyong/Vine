# window backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The module's current design is `../design/window-design.md`; the ownership rule for a window (who may
create one, and what a handle carries) is stated there in 2.5-2.7 and is not built yet.

## 1. Actionable Now (No Trigger)

Empty.

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| W1 | A consumer for the window contract, or its deletion | Either a host implements `WindowContext` and feeds it through `postEvent()` (then the three resize spellings - the `resized` signal, `WindowEvent::Resize` and `ResizeEvent` - collapse to one, and `WindowEvent` / `exposed` get their first consumer), or the contract is removed and the module is left as the input vocabulary it is used as today | a host that is not the Qt one has to feed the framework (a headless or SDL/GLFW host appears), or a release audit still finds zero production references to `WindowContext` (`postEvent()` has none today) | `../design/window-design.md` 6.3 / 9.2 |
| W2 | Window creation as a platform backend | An owning `Window` (create / destroy / resize) plus the factory contract that makes it, both in `window`; one `window_backend_<platform>` plugin per platform implements the factory and registers like `gfx_backend_vk` does for `graphics`; the handle it hands over carries its platform API (`window-design.md` 2.7). `DevicePresentation::Probe` - today a window owned by the Vulkan backend - then asks this contract instead | a host that has no window of its own needs to render (today only the vk backend's `Probe` mode answers that, inside the backend), or a second render backend has to present into a window | `../design/window-design.md` 2.5 / 2.6 / 6.4 |
