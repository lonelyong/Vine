# the windowing module: the event vocabulary, and who may create a window

> **Status**: current
> **Last verified**: 2026-12-05
> **Scope**: the platform-neutral input values every layer exchanges (`KeyCode` / `MouseButton` / `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent`), the window contract and its factory (`Window`, `WindowOptions`, `WindowCreateResult`, `NativeWindowHandle`, `createWindow`), and the rule that decides who may create a window (2.5-2.8). X11 and Win32 are implemented; Cocoa is a placeholder that refuses with a sentence. The Vulkan backend's `Probe` device presents through a window the module created.
> **Sources**: `src/base/windowing/sdk/vine/windowing/**`, `src/base/windowing/src/**`, `tests/test_windowing`, `src/base/crash/CMakeLists.txt` (the platform-half precedent), `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp`, `src/plugins/gfx_backend_vk/src/internal/DeviceWindows.cpp`, `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp`, `src/fw/appfw/src/gui/SurfaceWindow.cpp`.
> **Backlog**: `../backlog/windowing.md`

## 1. Overview

### 1.1 Problem and background

Rendering, camera manipulation and the application framework all need the window's size, visibility, native handle and input events, but none of them should depend on a platform
window library, and the base layer should not create the window. `windowing` provides the **platform-neutral event vocabulary** those layers exchange.

**The word "window" had three owners in this tree, and none of them was this module.** The GUI host owns the real window (`appfw::gui::SurfaceWindow`, a Qt window); `graphics` receives a tagged native handle as device input (`DeviceDesc::native_handle`, `DevicePresentation::Handle`) and presents into it; and the Vulkan backend asks this module for the window a `DevicePresentation::Probe` device owns, which is that enum's default. What `windowing` owns is the **vocabulary** - key, mouse, scroll and resize values, used by `graphics` (`InputRouter::pushEvent`) and by the GUI host - and the **contract and the one factory** (`Window`, `createWindow()`) whose platform half creates a window for a host that has none: X11 and Win32 create, Cocoa refuses with a sentence (2.5). The read-only `WindowContext` with its `WindowEvent` existed here and was removed when no host implemented it (9.2, `D9`).

Two consequences follow, and both are stated where they act:

- The module is named for the CONCERN, not for an object: `windowing` covers the events a window produces and the `Window` it creates, so the name holds in both states (2.8, `D5`-`D7`).
- "Who may create a window" was unanswered, so the render backend answered it for itself. 2.5-2.7 state the rule that replaced that answer: the backend creates no window, and the one the framework creates (`Probe`) is this module's (2.6, `C6`).

```mermaid
flowchart LR
    HostWin["host window (Qt SurfaceWindow)"] -->|"NativeWindowHandle"| Device["graphics device (DeviceDesc::native_handle)"]
    ModuleWin["windowing::createWindow() (X11 / Win32)"] -->|"NativeWindowHandle"| Device
    Device --> Surface["vk backend: VkSurfaceKHR"]
    Device -.->|"Probe: pumps the window it owns"| ModuleWin
    Values["windowing: key / mouse / scroll / resize values"] -->|"InputRouter::pushEvent"| Device
```

### 1.2 Goals

- Define the cross-platform event values (key / mouse / wheel / resize) once, for every layer that produces or consumes them.
- Keep the platform out of the base layer's INTERFACE: the window contract and the event values are platform-neutral, and exactly one `.cpp` per OS implements the contract behind them (2.5).
- One owner for "a window exists": state who may create one, and what it takes to present into it (2.5-2.7), instead of letting each backend answer it.
- A native handle that crosses a module boundary states which platform API it belongs to (2.7).

### 1.3 Non-goals

- No window for the HOST: a Qt host keeps its own window, and `createWindow()` is for a host that has none. The one consumer in the tree is a render backend's `Probe` mode, which asks for its window and pumps it (2.6).
- No platform translation of a HOST's window (a Qt host maps its own events); the platform half maps only the window it created itself (2.5).
- No input translation of a created window yet: it reports size, position and a close request, and key / mouse / scroll mapping waits for a consumer (backlog `W3`).
- No stored window state, and no read-only window interface: the one that existed was removed for want of a consumer (`D9`).
- No plugin or registry for window creation (`D10`, `ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md`), and no Cocoa implementation: the macOS file is a placeholder that refuses with a sentence (2.5).

### 1.4 One-paragraph conclusion

`windowing` is the base layer's **event vocabulary** and the **owner of the window contract**: it defines the values a host produces and the render and interaction layers consume, and it creates a window for a host that has none - through one factory whose implementation is one file per OS compiled into the module (2.5), never a plugin and never inside the render backend.

## 2. Design Points

### 2.1 Values for events, a contract for the window

The event half is values: enum vocabularies and plain structures, no object, no handle, no lifetime. The window half is a contract (`Window`, `WindowOptions`, `WindowCreateResult`, `NativeWindowHandle`) and one factory, which X11 and Win32 implement and Cocoa refuses with a sentence (2.5). A host builds the values from its own window and hands them over; the SDK itself opens no handle (`G1`, `N1`).

### 2.2 Dependencies point only upward

The event values depend only on `vn::Global` (String / math) and the standard library; they are plain structures with no `vn::Core` object behind them.
The window contract adds `vn::Core` (`Object`, `Signal`, the `sptr` / `wptr` handles) and no platform library: each platform half resolves its own entry points at run time (2.5).
The rendering layer and the GUI host depend on `windowing`; `windowing` depends on neither.

### 2.3 One vocabulary, produced by the host or by the module's own window

A host - or the module's own `Window` (2.5) - translates its native events into `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent` and hands the value to the layer that wants it (`InputRouter::pushEvent` for the render/interaction path). There is no dispatch entry in this module: the value IS the interface, so a test and a real host produce exactly the same thing (`G4`, `G11`).

### 2.4 Responsibility boundary

| Role | Responsibility |
| --- | --- |
| external host | owns the real window and builds the event values from it (`SurfaceWindow` is the Qt one) |
| `windowing`'s platform half | creates and owns the real window when a host has none, and maps that window's platform events into the vocabulary (2.5) |
| rendering layer | consumes the values (`InputRouter`, `CameraManipulator::onResize`) and receives the window handle as device input; it does not own the window (2.6) |

### 2.5 The module owns the concept; a platform half implements it

- **What**: the contract lives in the SDK - `Window`, `WindowOptions`, `WindowCreateResult`, `NativeWindowHandle`, and one factory `createWindow()` - whose argument rule lives in `Window.cpp` (the contract's out-of-line half), while each platform half implements `createPlatformWindow()` in one file per OS in the module's `src/` (`WindowX11`, `WindowWin32`, `WindowCocoa` - one `.cpp` each), chosen by CMake, the others marked `HEADER_FILE_ONLY` (`src/base/crash/CMakeLists.txt` is the same shape). macOS is a placeholder that answers a reason, not an `#error`.
- **Why**: `G8` - a window API is fixed by the operating system the binary runs on, so a registry of window backends would offer a choice no machine can make; `G2` - the only plugin loader in the tree belongs to `appfw`, and a `base` module may not depend on it, so a registrar would need a host to have loaded the module or a second loader inside `base`. `G6` - `base/crash` already adds a platform this way: one file per OS and a CMake line that marks the others `HEADER_FILE_ONLY`, so a reader has met the shape. (The Vulkan backend's internal `WindowSystem` is a single file with per-platform branches - the shape a plugin with one connection object per platform and no platform library in its link line keeps; the module, whose halves own whole platform APIs, follows the CMake-selected shape.) It also gave the word "window" an owner again: the host creates its own window, `graphics` consumes a tagged handle, and the Vulkan backend asks THIS module for the one a `Probe` device owns - one answer for the window the framework creates (`G1`, `G5`).
- **Boundary**: the SDK names no platform type and includes no platform header; the platform file holds the `<windows.h>` include or the Xlib declarations, and no toolkit. The module links no platform library - the X11 half resolves `libX11` with `dlopen` - so a headless process still loads and "no display" is a sentence (`G10`). A render API stays a plugin because it IS a product choice; a window API is not (`D10`). The contract is built and has one consumer: `DevicePresentation::Probe` asks for its window (2.6).

### 2.6 A render backend presents into a window; it does not create one

- **What**: the rendering side receives a tagged native handle as creation input (`DeviceDesc::native_handle`, `DevicePresentation::Handle`) and presents into it. It creates no window of its own: `DevicePresentation::Probe` asks `windowing::createWindow()` and the handle it gets travels the same route as a host window's.
- **Why**: `G1`, `G5` - "a window exists" must have one owner, or the backend that creates it cannot be replaced without changing where the window comes from. `G10` - two lifetimes (a device-owned window and a host window) is the defect the Vulkan backend's own comment admitted ("one lifetime to obey"): it kept two X connections, one for the surface and one for the window it made.
- **Boundary**: the one window the framework creates is a `Probe` device's, and it is the module's. The device holds the `sptr<Window>`, pumps `processEvents(window)` at each presenting frame's start and acts on `closeRequested` by dropping the window and detaching its target; the backend's `WindowSystem` keeps surface creation only (`DeviceWindows.cpp`, `WindowSystem.cpp`).

### 2.7 The native handle carries the API it belongs to

- **What**: a handle that crosses a module boundary is a value of `{ void* value, NativeApi api }` (`Xcb` / `Xlib` / `Win32` / `Cocoa`), not a bare `void*`.
- **Why**: `G4` - a `void*` says nothing about which library may interpret it; `G10` - the pairing is a lifetime fact (an Xlib window on an xcb connection is not "close enough"); `G11` - the failure it causes is a window that never presents, not an error. The Vulkan backend opens the surface connection a handle's API names, on first use, and the `Probe` window lives on the module's own `Display` - so a Probe device holds two connections (the window's, and the Xlib one its surface is created through) while a Qt xcb host holds one. It picks `vkCreate*SurfaceKHR` by platform, so a bare pointer works only while one library owns both ends - the assumption a module-owned window half ends.
- **Boundary**: the enum is ours and platform-neutral; no platform header appears here (`C5`). The tag is carried by the handle, not stored on the window: the same window can be described to two consumers. The Vulkan backend opens a connection only for the API a handle names (see `WindowSystem::createSurface`), and the module's window keeps its own display, so a `Probe` device holds two connections while a Qt xcb host holds one - and every surface is created by the extension the handle's tag selects, never by "whichever library accepts the other's window".

### 2.8 The name is the concern, not the object

- **What**: the module is `src/base/windowing`, namespace `vn::windowing`, headers `vine/windowing/`, target `vn::Windowing`, macros `VN_WINDOWING_*`; the values keep their names (`KeyEvent`, `MouseEvent`, ...).
- **Why**: `G1`, `G6`, `G12` - `windowing` names the concern the module owns and is true in both states: the events a window produces today, and the owning `Window` it creates. The tree's domain-to-type pattern keeps the two distinguishable (`models::Model`, `geom::Box`); `window::Window` would be its only same-word pair. `G10` - the rename was paid while the module was header-only (no library file, no ABI), the cheapest moment it ever had; once `W2` landed, the namespace carried symbols a consumer links and the rename would have been an ABI event.
- **Boundary**: this page follows (`windowing-design.md`). The Vulkan backend's internal `WindowSystem` keeps its name and now does exactly that - create surfaces (`D7`).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | platform-neutral key codes / mouse buttons / modifiers | `KeyCode` / `MouseButton` / `ModifierKey` bit flags | landed |
| F2 | input events | `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent` | landed |
| F5 | creation by the module's platform half | an owning `Window` + `createWindow()`, implemented by one file per OS; a `Probe` device presents through it | landed (X11, Win32; Cocoa a placeholder) |

### 3.1.1 F1 key codes / mouse buttons / modifiers

- **Behaviour**: `KeyCode` covers letters / digits / function keys / arrows / modifiers / editing / keypad; `MouseButton` includes XButton1/2;
  `ModifierKey` is a bit flag (`VN_ENABLE_ENUM_FLAGS`).
- **Constraints** (C1): the enum values are platform-neutral; the host maps native key codes into them.
- **Requirements** (R1): a new key code is a new enumerator and changes no other type.
- **Acceptance** (T6): `WindowingVocabularyTest.ModifierKeysCombineAsBitFlags`, `WindowingVocabularyTest.MouseButtonsKeepTheirThumbButtons`.
- **Caveats** (N1): `KeyEvent::repeat` marks auto-repeat, not a press count.

### 3.1.2 F2 input events

- **Behaviour**: `KeyEvent{code, modifiers, pressed, repeat}`;
  `MouseEvent{button, modifiers, x, y, dx, dy, pressed}`; `ScrollEvent{deltaX, deltaY, modifiers, x, y}`;
  `ResizeEvent{width, height}`.
- **Constraints** (C2): `MouseEvent::button` is `None` for a pure move; the pointer coordinates are in the surface's logical space (one definition for `MouseEvent` and `ScrollEvent`), while `ResizeEvent` is in device pixels - the swapchain extent; `ResizeEvent` is `{width, height}` positionally, because a consumer builds it that way.
- **Requirements** (R2): the event types are values with stated defaults; they hold no window pointer.
- **Acceptance** (T4): `WindowingVocabularyTest.EventValuesStartAtTheirDocumentedDefaults`, `WindowingVocabularyTest.ResizeEventTakesWidthThenHeight`.
- **Caveats** (N2): the wheel delta is in lines / notches, decided by the host.

### 3.1.5 F5 creation by the module's platform half

- **Behaviour**: when the framework itself has to create a window - a `Probe` device, a tool without a host window - the owning `Window` comes from `windowing::createWindow()`, whose implementation is the module's platform half. The window hands out its tagged native handle, its client size, its title and its visibility, and reports the lifecycle a presentation target consumes (`closeRequested`) plus the client size the platform settled on (`resized`), which a host reads instead of the value it passed to `resize()` (2.5, 2.7, 6.5). The device that owns one holds the `sptr<Window>`, pumps `processEvents(window)` at each presenting frame's start and drops it on a close request (2.6).
- **Constraints**: C5, C6.
- **Requirements**: R5.
- **Acceptance**: T7.
- **Caveats**: 6.4, 6.5.

## 4. Public Interface

### 4.1 Event types

| Type | Fields |
| --- | --- |
| `KeyEvent` | `code` / `modifiers` / `pressed` / `repeat` |
| `MouseEvent` | `button` / `modifiers` / `x,y` / `dx,dy` / `pressed` |
| `ScrollEvent` | `deltaX,deltaY` / `modifiers` / `x,y` |
| `ResizeEvent` | `width,height` |

The enums `KeyCode`, `MouseButton` and `ModifierKey` are part of the same surface (the member lists are in the headers).

### 4.2 Window types

| Type | Contract |
| --- | --- |
| `WindowOptions` | what a window is created with: `title` (UTF-8), client `width` / `height` in pixels (positive), `visible` |
| `WindowCreateResult` | `window` or `reason`; exactly one is set |
| `NativeApi` | which library may interpret a handle: `None` / `Xcb` / `Xlib` / `Win32` / `Cocoa` |
| `NativeWindowHandle` | `value` + `api`, carried by value; `isValid()` |
| `Window` | the owning window: `nativeHandle` / `width` / `height` / `isVisible` / `title`, `setTitle` / `resize` / `show` / `hide` / `requestClose` / `processEvents`, and the `resized` / `closeRequested` signals (2.5, 2.6) |
| `createWindow` | the factory: answers the window or the sentence saying why there is none (2.5) |

The headers are `vine/windowing/Window.hpp` and `vine/windowing/NativeWindowHandle.hpp`; the platform halves are one file per OS under `src/` (X11 and Win32 implemented, Cocoa a placeholder).

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | the enum values are platform-neutral; the native key mapping lives in the host. |
| C2 | `MouseEvent::button` is `None` for a pure move; pointer coordinates are surface-logical, `ResizeEvent` is in device pixels, and `ResizeEvent` is `{width, height}` positionally. |
| C5 | the SDK holds no platform header, type or `#ifdef`; each platform is one file under `src/`, chosen by CMake, and the module links no platform library - the X11 half resolves its entry points with `dlopen` (2.5). |
| C6 | a render backend presents into the tagged handle it is given and creates no window; a `Probe` device's window is created by `windowing::createWindow()`, owned by the device and pumped at each presenting frame's start (2.6). |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | a new key code is a new enumerator and changes no other type. |
| R2 | the event types are values and hold no window pointer. |
| R5 | a native handle that crosses a module boundary states its platform API; a bare `void*` is not enough once two libraries can create windows (2.7). |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | the event values depend only on `vn::Global` and the standard library; the window contract adds `vn::Core` (`Object` / `Signal` / the `sptr` handles); the module links no platform library and no base module. |
| N4 | a created window is closed only by its owner: the platform raises `closeRequested` (the title bar's button or `requestClose()`) and never destroys what the caller holds. |
| N5 | the module starts no thread and holds no event loop: `processEvents()` delivers what the platform queued, on the calling thread (2.6, 6.5). |
| N6 | a signal handler may release the window's last reference: `Window::processEvents()` holds a reference until the platform dispatch returns (the hold is the contract's, not each half's), so the window is destroyed after the pump, never inside its own dispatch (2.5). |

## 6. Caveats and Traps

### 6.2 Platform code leaking into the contract

- How it fails: a platform header, type or `#ifdef` appears in the module's SDK, and every consumer of the vocabulary starts compiling against the platform - the event values stop being portable, which is the reason the module exists.
- How to detect it: a platform header or an `#ifdef` under `sdk/`, or `vn::Windowing` naming a platform library in its link line.
- How to prevent it: one platform file per OS under `src/`, chosen by CMake, and the library entry points resolved with `dlopen`; the SDK accepts only platform-neutral event values (2.5).

### 6.4 A bare handle across a platform boundary

- How it fails: a window created by Xlib is handed to a surface creator that expects xcb (or vice versa). Creation succeeds, the swapchain never presents, and the window stays black - no error is raised at the hand-off.
- How to detect it: the surface is created and the first frames never reach the present path; the backend logs a surface the device accepted but cannot acquire from.
- How to prevent it: the handle states its `NativeApi` (2.7, R5); the two ends refuse a mismatch instead of guessing.

### 6.5 A resize is a request, and the platform answers later

- How it fails: a consumer calls `resize()` and reads `width()` on the next line, then builds a swapchain for a size the platform never applied (or, worse, for zero when the window is still unmapped).
- How to detect it: the size the platform settled on disagrees with the one that was requested, or arrives only after the caller has moved on (measured: on X11 `XSync` returns before a reparenting manager has acted, so a round trip proves nothing).
- How to prevent it: act on `resized`, never on the value passed to `resize()`; a caller that must have the new size pumps `processEvents()` until it reports. Win32 is the fast half (its `WM_SIZE` arrives inside the call) and X11 the slow one - code that relies on either order breaks on the other.

### 6.6 An Xlib display connection does not survive its server

- How it fails: the X server goes away (logout, a remote display, a crash). Xlib reports the fatal I/O error through a PROCESS-WIDE handler whose default prints `XIO: fatal IO error` and terminates the process, and a replacement handler that returns still ends it. The module cannot answer "the display is gone" as a value, and every connection in the process - the module's window, the backend's surface connections, the host's own - fails at once.
- How to detect it: the process dies with the Xlib I/O message rather than a module diagnostic, and nothing in the window contract was asked.
- How to prevent it: nothing inside this module can. A dead connection is not recoverable through Xlib, and `XSetIOErrorHandler` exists for logging or emergency cleanup only. This is the accepted residual cost of the platform half: a host that must survive a display crash runs its UI in a child process, or treats the X server's lifetime as its own (2.5, `C5`).

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D2 | `windowing` translates a HOST's platform events | the contract would depend on Qt / X11 / Win32; only the window the module created itself is mapped, in its platform half (2.5). | — |
| D5 | rename the module to `WindowBase` (the `iobase` pattern: target says Base, vocabulary stays the domain) | the name would be true for the wrong reason and would have to change back once the owning `Window` lands; `windowing` is the adopted name instead (2.8), so this pattern is not used here (`G6`, cost of a second rename). | — |
| D6 | rename to `Winsys` | in a module whose reason to exist is platform neutrality, `Win` reads as Microsoft Windows; `sys` also competes with the sibling `vn::System`, and the tree spells its module words out (`IO`, `System`) (`G4`, `G6`). | — |
| D7 | rename to `WindowSystem` | "window system" means X11 / Win32 - the thing `D2` and `C5` exclude; and the Vulkan backend already has an internal class of that name that creates surfaces, so the tree would hold two `WindowSystem`s meaning different things (`G1`, `G4`). | — |
| D8 | keep window creation inside the render backend (today's `Probe` default) | the device would own a window it cannot describe, keep a second connection for it, and the backend would stop being interchangeable (`G1`, `G5`, `G10`); 2.6 states the rule it breaks. | — |
| D9 | keep the read-only window contract (`WindowContext`, `WindowEvent`, `exposed`) and grow it | no host implemented it; its only consumer was its own test, and it duplicated what `InputRouter` already carries (two input paths, one of them never fired). A contract with no consumer is not kept warm: the owning `Window` arrived with the platform half (`W2`), and `N4` holds for it. | — |
| D10 | a `WindowBackend` registry plus one `window_backend_<platform>` plugin per OS | a window API is fixed by the target OS, so the registry would offer a choice no machine can make (`G8`); the only plugin loader lives in `appfw`, which a base module may not depend on (`G2`); `base/crash` already adds its platform halves with one file per OS and a CMake line that marks the others `HEADER_FILE_ONLY`. The `Window` contract makes a registry addable later without an API break. | `ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T4 | every event value starts at its documented default | `WindowingVocabularyTest.EventValuesStartAtTheirDocumentedDefaults` |
| T5 | `ResizeEvent` is `{width, height}` positionally | `WindowingVocabularyTest.ResizeEventTakesWidthThenHeight` |
| T6 | modifiers combine as bit flags; the thumb buttons stay distinct | `WindowingVocabularyTest.ModifierKeysCombineAsBitFlags`, `WindowingVocabularyTest.MouseButtonsKeepTheirThumbButtons` |
| T7 | a created window carries a tagged handle, the client size it was asked for, reports a resize and a close request without being destroyed, may be released from a signal handler, and ignores a non-positive resize | `WindowTest.ACreatedWindowReportsTheHandleAndClientSizeItWasAskedFor`, `WindowTest.ResizeReportsTheSizeThePlatformSettledOn`, `WindowTest.RequestCloseReportsWithoutDestroyingTheWindow`, `WindowTest.TitleAndVisibilityFollowTheCalls`, `WindowTest.TheOwnerMayReleaseTheWindowFromASignalHandler`, `WindowTest.ANonPositiveResizeIsIgnored`, `WindowCreationTest.CreationRefusesANonPositiveSize`, `WindowCreationTest.AnInvisibleWindowComesUpUnmappedAndShowMapsIt` |
| T8 | a `Probe` device presents through the module's window, refuses a window it did not make, ends the presentation on a close request, and recovers from a failed move of the same window | `VkProbeTest.AProbeDeviceBringsUpItsOwnWindowAndPresents`, `VkProbeTest.AProbeDeviceRefusesAWindowItDidNotMake`, `VkProbeTest.AWindowAlreadyServedIsRefusedWithItsReason`, `VkProbeTest.ACloseRequestOnTheProbeWindowEndsThePresentation`, `VkProbeTest.AFailedMoveDropsTheBindingAndTheSameWindowCanBeAnnouncedAgain` |
| T9 | a native handle is valid only with both a value and its API, and the API is part of its identity | `WindowingVocabularyTest.AHandleIsValidOnlyWithAValueAndItsApi` |

## 9. Status and Evolution

### 9.1 Current Status

The vocabulary is live: `KeyCode` / `MouseButton` / `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent` are produced by the hosts and consumed by `graphics` (`InputRouter::pushEvent` -> `CameraManipulator::onMousePress` / `onScroll` / `onKeyDown` / `onResize`) and by the GUI host. The window contract is live too: `createWindow()` returns an owning `Window`, the X11 and Win32 halves create it, and the Cocoa half refuses with a sentence. Its one consumer in the tree is the Vulkan backend's `Probe` mode: the device asks for the window, presents through it with the surface extension the handle's tag selects (`VK_KHR_xlib_surface` on X11), and pumps `processEvents()` at each presenting frame's start; the GUI host owns its Qt window and states it with `DevicePresentation::Handle` (2.6).

### 9.2 Known Gaps and Backlog

1. **Input of a created window** (`W3`): `KeyEvent` / `MouseEvent` / `ScrollEvent` from the window the module owns. Nothing consumes them yet - the `Probe` window's input is ignored and the GUI host maps its own - so the mapping waits for a consumer (`G8`); the platform halves already own the event loops it would read.
2. **Window position** (`W4`): `Window::moved` was removed because nothing read it and its two halves disagreed on the reference frame (9.3); a host that needs the screen position of a module-created window states the frame and the trigger in `W4`.

### 9.3 Compatibility and Migration

The module was renamed from `window` to `windowing` with nothing built against it (2.8): directory `src/base/windowing`, namespace `vn::windowing`, headers `vine/windowing/`, target `vn::Windowing`, macros `VN_WINDOWING_*`, tests `test_windowing`. A consumer outside this tree updates its `#include` paths and namespace. `WindowContext`, `WindowEvent` and the `VN_WINDOW_API` / `VN_WINDOW_LIB` macros were deleted earlier in the same round; no consumer used them, so nothing migrates. The event values keep their names, fields and defaults, and a consumer's `target_link_libraries(... vn::Windowing)` is unchanged - but the target is a shared library with an export macro (`VN_WINDOWING_API`), so `libvnWindowing` joins the installed set (9.2). The window handle that crosses a module boundary is a `NativeWindowHandle` (`DeviceDesc::native_handle`, `WindowPresentTarget::setWindowHandle` / `nativeHandle()`): a consumer that passed a bare `void*` states its API once, which is the change `R5` exists to force.

`Window::moved` was removed in the same round. It had no consumer in the tree, and its two halves disagreed under one sentence: X11's `ConfigureNotify` position is relative to the parent (a window manager's frame), while Win32 answered the outer frame's SCREEN position - one name, two meanings (`G4`, `G8`; the removal follows `D9`). A host that needs the position of a window the module created states the reference frame in backlog `W4`.

The tagged handle is also a BACKEND CONTRACT event: `DeviceDesc::native_handle`, `RenderDevice::createSurfaceTarget` and `WindowPresentTarget::setWindowHandle` / `nativeHandle` changed from a bare `void*` to `NativeWindowHandle` (a pointer plus its `NativeApi`), so the backend contract revision moved to `9u` (`BackendAbi.hpp`; `graphics-rendering.md` 9.3). A backend module built against `8u` must be rebuilt.

`Window::processEvents()` is no longer virtual: the lifetime hold a signal handler relies on is the contract's (`N6`), and the platform halves implement the protected `dispatchPlatformEvents()`. A consumer compiled against the previous header must be recompiled; no source-level call changes.

## 10. References

### 10.1 Code

- `src/base/windowing/sdk/vine/windowing/**`
- `src/base/windowing/src/Window.cpp` (the contract's out-of-line half and the factory's argument rule), `WindowPlatform.hpp` (the internal declaration the halves share) and the three platform halves beside them
- `tests/test_windowing/WindowingTest.cpp`, `tests/test_windowing/WindowTest.cpp`
- `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp` (surface creation for a tagged handle) and `DeviceWindows.cpp` (the window a `Probe` device owns, and its pump)
- `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp` (`DeviceDesc::native_handle`, `DevicePresentation`)
- `src/viz/graphics/sdk/vine/graphics/RenderArea.hpp` (the handle comparison the host asks)
- `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp` (the live input path)
- `src/fw/appfw/src/gui/SurfaceWindow.cpp` (the host window)

### 10.2 Documents and ADRs

- `.ai/design/graphics-architecture.md`
- `.ai/design/appfw-render-surface.md`
- `ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md` (why there is no registry)
- `../backlog/windowing.md` (`W3`, `W4`)

### 10.3 External Sources

- the native event models of Qt / X11 / Win32 (the mapping lives in each host).
