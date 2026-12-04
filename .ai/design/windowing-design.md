# the windowing module: the event vocabulary, and the window backend's rules

> **Status**: current
> **Last verified**: 2026-12-04
> **Scope**: the platform-neutral input values every layer exchanges (`KeyCode` / `MouseButton` / `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent`), and the rule that decides who may create a window (2.5-2.8); the module holds no window object yet, and the backend that would create one is not built.
> **Sources**: `src/base/windowing/sdk/vine/windowing/**`, `tests/test_windowing`, `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp`, `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp`, `src/fw/appfw/src/gui/SurfaceWindow.cpp`.
> **Backlog**: `../backlog/windowing.md`

## 1. Overview

### 1.1 Problem and background

Rendering, camera manipulation and the application framework all need the window's size, visibility, native handle and input events, but none of them should depend on a platform
window library, and the base layer should not create the window. `windowing` provides the **platform-neutral event vocabulary** those layers exchange.

**Today the word "window" has three owners in this tree, and none of them is this module.** The GUI host owns the real window (`appfw::gui::SurfaceWindow`, a Qt window); `graphics` receives a native handle as device input (`DeviceDesc::native_handle`, `DevicePresentation::Handle`) and presents into it; and the Vulkan backend creates a window of its own for `DevicePresentation::Probe`, which is that enum's default (`WindowSystem::openOwnWindow()`). What `windowing` owns is the **vocabulary** - key, mouse, scroll and resize values, used by `graphics` (`InputRouter::pushEvent`) and by the GUI host - and nothing else: a read-only `WindowContext` with its `WindowEvent` existed here and was removed when no host implemented it (9.2, `D9`).

Two consequences follow, and both are stated where they act:

- The module is named for the CONCERN, not for an object: `windowing` covers the events a window produces today and the `Window` the plan adds, so the name holds in both states and no second rename is owed (2.8, `D5`-`D7`).
- "Who may create a window" was unanswered, so the render backend answered it for itself. 2.5-2.7 state the rule that replaces that answer.

```mermaid
flowchart LR
    HostWin["host window (Qt SurfaceWindow)"] -->|"void* nativeHandle"| Device["graphics device (DeviceDesc::native_handle)"]
    Device --> Surface["vk backend: VkSurfaceKHR"]
    Surface -.->|"Probe (the default): own window"| OwnWin["window created inside the backend"]
    Values["window: key / mouse / scroll / resize values"] -->|"InputRouter::pushEvent"| Device
```

### 1.2 Goals

- Define the cross-platform event values (key / mouse / wheel / resize) once, for every layer that produces or consumes them.
- Keep the base layer free of platform code: a platform window is created by a backend, never here (2.5).
- One owner for "a window exists": state who may create one, and what it takes to present into it (2.5-2.7), instead of letting each backend answer it.
- A native handle that crosses a module boundary states which platform API it belongs to (2.7).

### 1.3 Non-goals

- No window object today: no creating / destroying / polling here. The external host owns the window; the owning `Window` the module is named after is designed in `../research/windowing-2026-12-04-window-backend.md` and gated by `W2` (2.5).
- No platform translation (the Qt / X11 / Win32 mappings live in their own hosts).
- No stored window state, and no read-only window interface: the one that existed was removed for want of a consumer (`D9`).
- No platform code in this module or in the base layer at all: an implementation of the contract is a backend (2.5), and it does not exist yet (backlog `W2`).

### 1.4 One-paragraph conclusion

`windowing` is the base layer's **event vocabulary**: it defines the key, mouse, scroll and resize values that a host produces and the render and interaction layers consume, and it states the rule for the window object it does not yet have - an owning `Window` arrives as a platform backend (2.5-2.6), never as code in the base layer or the render backend.

## 2. Design Points

### 2.1 Values only: the module owns no window

The module defines event values and enum vocabularies; it holds no object, opens no handle and queries no window. A host builds the values from its own window and hands them over, so the module has no lifetime of its own to manage (`G1`, `N1`).

### 2.2 Dependencies point only upward

`windowing` depends only on `vn::Global` (String / math) and the standard library; the values are plain structures with no `vn::Core` object behind them.
The rendering layer and the GUI host depend on `windowing`; `windowing` depends on neither.

### 2.3 One vocabulary, produced by the host

A host translates its native events into `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent` and hands the value to the layer that wants it (`InputRouter::pushEvent` for the render/interaction path). There is no dispatch entry in this module: the value IS the interface, so a test and a real host produce exactly the same thing (`G4`, `G11`).

### 2.4 Responsibility boundary

| Role | Responsibility |
| --- | --- |
| external host | owns the real window and builds the event values from it (`SurfaceWindow` is the Qt one) |
| rendering layer | consumes the values (`InputRouter`, `CameraManipulator::onResize`) and receives the window handle as device input; it does not own the window (2.6) |

### 2.5 The module owns the concept; an implementation is a backend

- **What**: the window *concept* lives here - the input values, and, when creation lands, an owning `Window` plus the factory contract that makes one. The *implementation* (an X11, Win32 or Cocoa window) is a plugin that implements the factory and registers the way `gfx_backend_vk` registers for `graphics`; it does not live in this module.
- **Why**: `G2` - this is the base layer, and its own `D2` plus `N1` forbid a platform dependency here; a factory contract is the same split the renderer already uses (framework contract, platform backend), so a plugin author learns one shape and meets it twice (`G6`, `G9`). It also gives the word "window" an owner again: today the host creates the window, `graphics` consumes a handle, and the Vulkan backend creates a window of its own - three answers, and none of them is the module that carries the name (`G1`, `G5`).
- **Boundary**: the contract names no platform. A backend owns exactly one platform; it answers a create request with a window or with the sentence that says why there is none (the `ModelFileRead{ model, reason }` / `IoError` shape, not a `bool`). Nothing of this is built today: the item is trigger-gated in `../backlog/windowing.md` `W2` (`G8`).

### 2.6 A render backend presents into a window; it does not create one

- **What**: the rendering side receives a native handle as creation input (`DeviceDesc::native_handle`, `DevicePresentation::Handle`) and presents into it. It may not bring up a window of its own.
- **Why**: `G1`, `G5` - "a window exists" must have one owner, or the backend that creates it cannot be replaced without changing where the window comes from. `G10` - two lifetimes (a device-owned window and a host window) is the defect the Vulkan backend's own comment admits ("one lifetime to obey"): it keeps two X connections, one for the surface and one for the window it made.
- **Boundary**: `DevicePresentation::Probe` - today the one place this rule is broken - survives only as a mode that *asks the window backend* for a window; the handle it gets then travels the same route as a host window's. The retirement is `../backlog/windowing.md` `W2`; until then `C6` states the exception as it is.

### 2.7 The native handle carries the API it belongs to

- **What**: a handle that crosses a module boundary is a value of `{ void* value, NativeApi api }` (`Xcb` / `Xlib` / `Win32` / `Cocoa`), not a bare `void*`.
- **Why**: `G4` - a `void*` says nothing about which library may interpret it; `G10` - the pairing is a lifetime fact (an Xlib window on an xcb connection is not "close enough"); `G11` - the failure it causes is a window that never presents, not an error. The Vulkan backend already holds two connections (`xcb` for the surface, Xlib for the probe window) and picks `vkCreate*SurfaceKHR` by platform, so a bare pointer works only while one library owns both ends - exactly what a window backend ends.
- **Boundary**: the enum is ours and platform-neutral; no platform header appears here (`C5`). The tag is carried by the handle, not stored on the window: the same window can be described to two consumers.

### 2.8 The name is the concern, not the object

- **What**: the module is `src/base/windowing`, namespace `vn::windowing`, headers `vine/windowing/`, target `vn::Windowing`, macros `VN_WINDOWING_*`; the values keep their names (`KeyEvent`, `MouseEvent`, ...).
- **Why**: `G1`, `G6`, `G12` - `windowing` names the concern the module owns and is true in both states: the events a window produces today, and the owning `Window` the plan adds. The tree's domain-to-type pattern keeps the two distinguishable (`models::Model`, `geom::Box`); `window::Window` would be its only same-word pair. `G10` - the rename was paid while the module is header-only (no library file, no ABI), the cheapest moment it will ever have; once `W2` lands, the namespace carries symbols a plugin links and would be an ABI event.
- **Boundary**: this page follows (`windowing-design.md`). The Vulkan backend's internal `WindowSystem` keeps its name until `W2` renames it to what it does - create surfaces (`D7`).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | platform-neutral key codes / mouse buttons / modifiers | `KeyCode` / `MouseButton` / `ModifierKey` bit flags | landed |
| F2 | input events | `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent` | landed |
| F5 | creation through a backend | an owning `Window` + a factory implemented by a platform plugin; the render side then receives its handle | not started (`W2`) |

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
- **Constraints** (C2): `MouseEvent::button` is `None` for a pure move; the coordinates are client-area pixels; `ResizeEvent` is `{width, height}` positionally, because a consumer builds it that way.
- **Requirements** (R2): the event types are values with stated defaults; they hold no window pointer.
- **Acceptance** (T4): `WindowingVocabularyTest.EventValuesStartAtTheirDocumentedDefaults`, `WindowingVocabularyTest.ResizeEventTakesWidthThenHeight`.
- **Caveats** (N2): the wheel delta is in lines / notches, decided by the host.

### 3.1.5 F5 creation through a backend

- **Behaviour**: when the framework itself has to create a window - a host without one, a second render backend - the owning `Window` comes from the factory contract a platform backend implements, and the window hands out its native handle plus the read-only queries it will need (2.5, 2.7).
- **Constraints**: C5, C6.
- **Requirements**: R5.
- **Acceptance**: none yet; the item is trigger-gated in `../backlog/windowing.md` `W2`, which states the trigger and the shape.
- **Caveats**: P4.

## 4. Public Interface

### 4.1 Event types

| Type | Fields |
| --- | --- |
| `KeyEvent` | `code` / `modifiers` / `pressed` / `repeat` |
| `MouseEvent` | `button` / `modifiers` / `x,y` / `dx,dy` / `pressed` |
| `ScrollEvent` | `deltaX,deltaY` / `modifiers` / `x,y` |
| `ResizeEvent` | `width,height` |

The enums `KeyCode`, `MouseButton` and `ModifierKey` are part of the same surface (the member lists are in the headers).

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | the enum values are platform-neutral; the native key mapping lives in the host. |
| C2 | `MouseEvent::button` is `None` for a pure move; the coordinates are client-area pixels; `ResizeEvent` is `{width, height}` positionally. |
| C5 | this module and the base layer hold no platform header, `#ifdef` or window-manager call; a native window is created by a backend that implements the factory contract (2.5). |
| C6 | a render backend presents into the handle it is given and creates no window; `DevicePresentation::Probe` is the single exception in the tree today and is retired by `../backlog/windowing.md` `W2` (2.6). |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | a new key code is a new enumerator and changes no other type. |
| R2 | the event types are values and hold no window pointer. |
| R5 | a native handle that crosses a module boundary states its platform API; a bare `void*` is not enough once two libraries can create windows (2.7). |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | `windowing` depends only on `vn::Global` and the standard library; it links no base module and no platform. |
| N4 | the module holds no window object: nothing in the tree may assume `vn::window` can create, query or own a window (`../backlog/windowing.md` `W2`). |

## 6. Caveats and Traps

### 6.2 Event translation stays in the host

- How it fails: a Qt / X11 / Win32 branch is pushed into `windowing` and the base layer is polluted by the platform.
- How to detect it: a platform header or an `#ifdef` appears in `windowing`.
- How to prevent it: the platform mapping stays in the host; `windowing` accepts only platform-neutral event values.

### 6.4 A bare handle across a platform boundary

- How it fails: a window created by Xlib is handed to a surface creator that expects xcb (or vice versa). Creation succeeds, the swapchain never presents, and the window stays black - no error is raised at the hand-off.
- How to detect it: the surface is created and the first frames never reach the present path; the backend logs a surface the device accepted but cannot acquire from.
- How to prevent it: the handle states its `NativeApi` (2.7, R5); the two ends refuse a mismatch instead of guessing.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | `windowing` creates / destroys / polls a window | the base layer provides the data context only; platform details belong to an implementation, which is a backend (2.5), never to this module. | — |
| D2 | `windowing` translates platform events | it would make base depend on Qt / X11 / Win32. | — |
| D5 | rename the module to `WindowBase` (the `iobase` pattern: target says Base, vocabulary stays the domain) | the name would be true for the wrong reason and would have to change back once the owning `Window` lands; `windowing` is the adopted name instead (2.8), so this pattern is not used here (`G6`, cost of a second rename). | — |
| D6 | rename to `Winsys` | in a module whose reason to exist is platform neutrality, `Win` reads as Microsoft Windows; `sys` also competes with the sibling `vn::System`, and the tree spells its module words out (`IO`, `System`) (`G4`, `G6`). | — |
| D7 | rename to `WindowSystem` | "window system" means X11 / Win32 - the thing `D1` / `D2` exclude; and the Vulkan backend already has an internal class of that name that creates surfaces, so the tree would hold two `WindowSystem`s meaning different things (`G1`, `G4`). | — |
| D8 | keep window creation inside the render backend (today's `Probe` default) | the device would own a window it cannot describe, keep a second connection for it, and the backend would stop being interchangeable (`G1`, `G5`, `G10`); 2.6 states the rule it breaks. | — |
| D9 | keep the read-only window contract (`WindowContext`, `WindowEvent`, `exposed`) and grow it | no host implemented it; its only consumer was its own test, and it duplicated what `InputRouter` already carries (two input paths, one of them never fired). A contract with no consumer is not kept warm: the owning `Window` arrives with a real backend (`W2`), and until then `N4` holds. | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T4 | every event value starts at its documented default | `WindowingVocabularyTest.EventValuesStartAtTheirDocumentedDefaults` |
| T5 | `ResizeEvent` is `{width, height}` positionally | `WindowingVocabularyTest.ResizeEventTakesWidthThenHeight` |
| T6 | modifiers combine as bit flags; the thumb buttons stay distinct | `WindowingVocabularyTest.ModifierKeysCombineAsBitFlags`, `WindowingVocabularyTest.MouseButtonsKeepTheirThumbButtons` |

## 9. Status and Evolution

### 9.1 Current Status

The vocabulary is live: `KeyCode` / `MouseButton` / `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent` are produced by the hosts and consumed by `graphics` (`InputRouter::pushEvent` -> `CameraManipulator::onMousePress` / `onScroll` / `onKeyDown` / `onResize`) and by the GUI host. The module holds no window object: the read-only contract was removed for want of a consumer (`D9`), and the owning `Window` is backlog `W2`. Window creation does not exist: the host owns the window, and the Vulkan backend's `Probe` mode is the one place a window is created inside the framework (2.6).

### 9.2 Known Gaps and Backlog

1. **Window creation as a backend** (`W2`): an owning `Window` plus a factory contract here, one `window_backend_<platform>` plugin per platform (2.5), and the handle carrying its `NativeApi` (2.7). `DevicePresentation::Probe` - today a window owned by the Vulkan backend - then asks that contract instead (2.6). The proposed surface (`Window`, `WindowBackend`, the registry, the handle type, the render path and the open pump question) is `../research/windowing-2026-12-04-window-backend.md`.
2. The module is header-only: `vn::Windowing` is an INTERFACE target, so there is no library file to link and no symbol to import (9.3).

### 9.3 Compatibility and Migration

The module was renamed from `window` to `windowing` with nothing built against it (2.8): directory `src/base/windowing`, namespace `vn::windowing`, headers `vine/windowing/`, target `vn::Windowing`, macros `VN_WINDOWING_*`, tests `test_windowing`. A consumer outside this tree updates its `#include` paths and namespace. `WindowContext`, `WindowEvent` and the `VN_WINDOW_API` / `VN_WINDOW_LIB` macros were deleted earlier in the same round; no consumer used them, so nothing migrates. The module is now a header-only vocabulary, `vn::Windowing` names the target (an INTERFACE library, so a consumer's `target_link_libraries(...)` is unchanged but no `libvnWindowing` file exists yet - `W2` adds sources and with them the export macro), and the event values keep their names, fields and defaults. The planned owning `Window` and the `NativeApi` value are backlog items, not API: nothing may be built against their names yet (9.2).

## 10. References

### 10.1 Code

- `src/base/windowing/sdk/vine/windowing/**`
- `tests/test_windowing/WindowingTest.cpp`
- `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp` (the `Probe` window and surface creation)
- `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp` (`DeviceDesc::native_handle`, `DevicePresentation`)
- `src/viz/graphics/sdk/vine/graphics/RenderArea.hpp` (the handle comparison the host asks)
- `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp` (the live input path)
- `src/fw/appfw/src/gui/SurfaceWindow.cpp` (the host window)

### 10.2 Documents and ADRs

- `.ai/design/graphics-architecture.md`
- `.ai/design/appfw-render-surface.md`
- `../research/windowing-2026-12-04-window-backend.md` (the proposed backend surface, `W2`)
- `../backlog/windowing.md` (`W2`)

### 10.3 External Sources

- the native event models of Qt / X11 / Win32 (the mapping lives in each host).
