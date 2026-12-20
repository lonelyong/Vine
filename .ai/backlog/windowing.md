# window backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The module's design is `../design/windowing-design.md`. The window contract, its platform half and the device's
presentation through it are built (X11 and Win32 create, Cocoa refuses with a sentence; a `Probe` device asks the module
for its window and pumps it). What remains open is the input a created window has not learned to report.

## 1. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| W3 | Input of a window the module created | `KeyEvent` / `MouseEvent` / `ScrollEvent` mapped by each platform half into the module's values (an X11 KeySym table, a Win32 `VK_*` table) and delivered by `processEvents()` | a consumer of a created window needs input - today a `Probe` window ignores it and the GUI host maps its own | `../design/windowing-design.md` 1.3, 9.2 |
| W4 | Position reporting for a window the module created | `Window::moved` was removed with no consumer, and its halves disagreed on the reference frame (X11 parent-relative vs Win32 screen). A host that needs it adds the signal back with ONE stated frame - client-area origin in screen coordinates - on every platform, plus a case that pins it under a reparenting window manager | a host needs the screen position of a window the module created (a companion popup, a drag-out ghost) | `../design/windowing-design.md` 9.2, 9.3 |
