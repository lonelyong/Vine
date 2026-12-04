# the window module: a platform-neutral window context

> **Status**: current
> **Last verified**: 2026-12-04
> **Scope**: the platform-neutral window and input vocabulary, and the read-only `WindowContext` contract; creating a window is not this module's job today - the rule that decides who may do it is stated here (2.5-2.7), the backend itself is not built.
> **Sources**: `src/base/window/sdk/vine/window/**`, `tests/test_window`, `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp`, `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp`, `src/fw/appfw/src/gui/SurfaceWindow.cpp`.
> **Backlog**: `../backlog/window.md`

## 1. Overview

### 1.1 Problem and background

Rendering, camera manipulation and the application framework all need the window's size, visibility, native handle and input events, but none of them should depend on a platform
window library, and the base layer should not create the window. `window` provides only a **platform-neutral window data context**.

**Today the word "window" has three owners in this tree, and none of them is this module.** The GUI host owns the real window (`appfw::gui::SurfaceWindow`, a Qt window); `graphics` receives a native handle as device input (`DeviceDesc::native_handle`, `DevicePresentation::Handle`) and presents into it; and the Vulkan backend creates a window of its own for `DevicePresentation::Probe`, which is that enum's default (`WindowSystem::openOwnWindow()`). What `window` owns is the **vocabulary** - key, mouse, scroll and resize values, used by `graphics` (`InputRouter::pushEvent`) and by the GUI host - plus the **contract** `WindowContext`, which no production code implements or consumes: only `tests/test_window` uses it.

Two consequences follow, and both are stated where they act:

- The module is named after the half that does not exist yet. `Window` - the owning half - is what the name promises; today the module holds its contract only. That is a debt in 9.2 and 6.3, not a reason to rename a module mid-transition (D5, D6, D7).
- "Who may create a window" was unanswered, so the render backend answered it for itself. 2.5-2.7 state the rule that replaces that answer.

```mermaid
flowchart LR
    HostWin["host window (Qt SurfaceWindow)"] -->|"void* nativeHandle"| Device["graphics device (DeviceDesc::native_handle)"]
    Device --> Surface["vk backend: VkSurfaceKHR"]
    Surface -.->|"Probe (the default): own window"| OwnWin["window created inside the backend"]
    Values["window: key / mouse / scroll / resize values"] -->|"InputRouter::pushEvent"| Device
    Contract["window: WindowContext, WindowEvent, exposed"] -.->|"tests only"| Nobody["no production consumer"]
```

### 1.2 Goals

- Define the cross-platform event types (key / mouse / wheel / window events).
- Define the read-only `WindowContext` interface plus its Signal events.
- A derived class wraps the real window and overrides the read-only queries; the host translates native events and injects them.
- One owner for "a window exists": state who may create one, and what it takes to present into it (2.5-2.7), instead of letting each backend answer it.
- A native handle that crosses a module boundary states which platform API it belongs to (2.7).

### 1.3 Non-goals

- No creating / destroying / polling a window in this module: today that belongs to the external host, and when the framework needs it, it belongs to a backend that implements this contract (2.5, `W2`).
- No platform translation (the Qt / X11 / Win32 mappings live in their own hosts).
- No stored window state; a query reads the real window.
- No platform code in this module or in the base layer at all: an implementation of the contract is a backend (2.5), and it does not exist yet (backlog `W2`).

### 1.4 One-paragraph conclusion

`window` is the base layer's **read-only window context**: `WindowContext` exposes title / size / visibility / native handle and Signals,
and the host injects events through the single `postEvent()`; creating, destroying and polling the window all stay outside, and when a host wants the framework to create one, it arrives as a backend that implements this contract - never as code inside the base layer or the render backend (2.5-2.6).

## 2. Design Points

### 2.1 Read-only interface, no window ownership

`WindowContext` does not create, destroy, poll or store; a derived class holds the actual window pointer and overrides `title()` / `width()` /
`height()` / `isVisible()` / `nativeHandle()` to query the live state.

### 2.2 Dependencies point only upward

`window` depends only on `vn::Core` (Object / RefCounted / intrusive_ptr / Signal) and `vn::Global` (String / math).
The rendering layer depends on `window`; `window` does not depend on the rendering layer.

### 2.3 One entry point for events

`postEvent()` is the only event exit; external injection and test synthesis both use it. The host translates native events into
`KeyEvent` / `MouseEvent` / `ScrollEvent` / `WindowEvent`.

### 2.4 Responsibility boundary

| Role | Responsibility |
| --- | --- |
| `WindowContext` | read-only queries + Signals + `postEvent()` |
| derived wrapper | holds the real window pointer, overrides the queries, translates native events and injects them |
| external host | creates / destroys / polls the real window |
| rendering layer | reads the native handle to build a surface; it receives the handle as device input and does not own the window (2.6) |

### 2.5 The module owns the concept; an implementation is a backend

- **What**: the window *concept* lives here - the input values, the read-only `WindowContext`, and, when creation lands, an owning `Window` plus the factory contract that makes one. The *implementation* (an X11, Win32 or Cocoa window) is a plugin that implements the factory and registers the way `gfx_backend_vk` registers for `graphics`; it does not live in this module.
- **Why**: `G2` - this is the base layer, and its own `D2` plus `N1` forbid a platform dependency here; a factory contract is the same split the renderer already uses (framework contract, platform backend), so a plugin author learns one shape and meets it twice (`G6`, `G9`). It also gives the word "window" an owner again: today the host creates the window, `graphics` consumes a handle, and the Vulkan backend creates a window of its own - three answers, and none of them is the module that carries the name (`G1`, `G5`).
- **Boundary**: the contract names no platform. A backend owns exactly one platform; it answers a create request with a window or with the sentence that says why there is none (the `ModelFileRead{ model, reason }` / `IoError` shape, not a `bool`). Nothing of this is built today: the item is trigger-gated in `../backlog/window.md` `W2` (`G8`).

### 2.6 A render backend presents into a window; it does not create one

- **What**: the rendering side receives a native handle as creation input (`DeviceDesc::native_handle`, `DevicePresentation::Handle`) and presents into it. It may not bring up a window of its own.
- **Why**: `G1`, `G5` - "a window exists" must have one owner, or the backend that creates it cannot be replaced without changing where the window comes from. `G10` - two lifetimes (a device-owned window and a host window) is the defect the Vulkan backend's own comment admits ("one lifetime to obey"): it keeps two X connections, one for the surface and one for the window it made.
- **Boundary**: `DevicePresentation::Probe` - today the one place this rule is broken - survives only as a mode that *asks the window backend* for a window; the handle it gets then travels the same route as a host window's. The retirement is `../backlog/window.md` `W2`; until then `C6` states the exception as it is.

### 2.7 The native handle carries the API it belongs to

- **What**: a handle that crosses a module boundary is a value of `{ void* value, NativeApi api }` (`Xcb` / `Xlib` / `Win32` / `Cocoa`), not a bare `void*`.
- **Why**: `G4` - a `void*` says nothing about which library may interpret it; `G10` - the pairing is a lifetime fact (an Xlib window on an xcb connection is not "close enough"); `G11` - the failure it causes is a window that never presents, not an error. The Vulkan backend already holds two connections (`xcb` for the surface, Xlib for the probe window) and picks `vkCreate*SurfaceKHR` by platform, so a bare pointer works only while one library owns both ends - exactly what a window backend ends.
- **Boundary**: the enum is ours and platform-neutral; no platform header appears here (`C5`). The tag is carried by the handle, not stored on the window: the same window can be described to two consumers.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | platform-neutral key codes / mouse buttons / modifiers | `KeyCode` / `MouseButton` / `ModifierKey` bit flags | landed |
| F2 | input events | `KeyEvent` / `MouseEvent` / `ScrollEvent` | landed |
| F3 | window events | `WindowEvent` (Resize / Move / Close / Focus / Minimize / Restore) | landed, unconsumed (6.3) |
| F4 | window contract | `WindowContext` queries + Signals (including `exposed`) + `postEvent()` | landed, unconsumed (6.3) |
| F5 | creation through a backend | an owning `Window` + a factory implemented by a platform plugin; the render side then receives its handle | not started (`W2`) |

### 3.1.1 F1 key codes / mouse buttons / modifiers

- **Behaviour**: `KeyCode` covers letters / digits / function keys / arrows / modifiers / editing / keypad; `MouseButton` includes XButton1/2;
  `ModifierKey` is a bit flag (`VN_ENABLE_ENUM_FLAGS`).
- **Constraints** (C1): the enum values are platform-neutral; the host maps native key codes into them.
- **Requirements** (R1): a new key code does not change the `WindowContext` interface.
- **Acceptance** (T1): the event dispatch cases in `tests/test_window/WindowTest.cpp`.
- **Caveats** (N1): `KeyEvent::repeat` marks auto-repeat, not a press count.

### 3.1.2 F2 input events

- **Behaviour**: `KeyEvent{code, modifiers, pressed, repeat}`;
  `MouseEvent{button, modifiers, x, y, dx, dy, pressed}`; `ScrollEvent{deltaX, deltaY, modifiers}`.
- **Constraints** (C2): `MouseEvent::button` is `None` for a pure move; the coordinates are client-area pixels.
- **Requirements** (R2): the event types are values and hold no window pointer.
- **Acceptance** (T2): `postEvent()` dispatches to the matching Signal.
- **Caveats** (N2): the wheel delta is in lines / notches, decided by the host.

### 3.1.3 F3 window events

- **Behaviour**: `WindowEvent{type, width, height, x, y}`; width and height are valid on `Resize`, x/y are valid on `Move`.
- **Constraints** (C3): a window lifecycle event only notifies; it does not create or destroy on the host's behalf.
- **Requirements** (R3): `Close` is a notification, not a close action; the host decides whether to really close.
- **Acceptance** (T3): the `windowEvent` Signal dispatches.
- **Caveats** (N3): the `Resize` size is the client area, borders excluded.

### 3.1.4 F4 window contract

- **Behaviour**: `title()` / `width()` / `height()` / `isVisible()` / `nativeHandle()` are pure virtual;
  `resized` / `moved` / `closed` / `focusIn` / `focusOut` / `exposed` / `key` / `mouse` / `scroll` / `windowEvent` Signals;
  `postEvent()` is the template entry.
- **Constraints** (C4): the queries are pure virtual, so a derived class must read the real window; `nativeHandle()` returns the platform handle.
- **Requirements** (R4): `postEvent()` is the only event exit; external injection and test synthesis share it.
- **Acceptance** (T4): `TestWindowContext` holds a `FakeNativeWindow`, overrides the queries and forwards the live state.
- **Caveats** (N3): with an empty native window each query returns its default; the contract has no production consumer today (N4, 6.3).

### 3.1.5 F5 creation through a backend

- **Behaviour**: when the framework itself has to create a window - a host without one, a second render backend - the owning `Window` comes from the factory contract a platform backend implements, and the window hands out the read-only contract plus its native handle (2.5, 2.7).
- **Constraints**: C5, C6.
- **Requirements**: R5.
- **Acceptance**: none yet; the item is trigger-gated in `../backlog/window.md` `W2`, which states the trigger and the shape.
- **Caveats**: P4 (`ResizeEvent` is a window fact living in an input header until the contract gets its consumer).

## 4. Public Interface

### 4.1 `WindowContext`

| Interface | Contract | Notes |
| --- | --- | --- |
| `title()` / `width()` / `height()` / `isVisible()` / `nativeHandle()` | read-only queries | a derived class reads the real window |
| `resized` / `moved` / `closed` / `focusIn` / `focusOut` / `exposed` | window Signals | `Signal<int,int>` / `Signal<>` |
| `key` / `mouse` / `scroll` / `windowEvent` | input Signals | event by reference |
| `postEvent(const TEvent&)` | the only event entry | inline template |

### 4.2 Event types

| Type | Fields |
| --- | --- |
| `KeyEvent` | `code` / `modifiers` / `pressed` / `repeat` |
| `MouseEvent` | `button` / `modifiers` / `x,y` / `dx,dy` / `pressed` |
| `ScrollEvent` | `deltaX,deltaY` / `modifiers` |
| `WindowEvent` | `type` / `width,height` / `x,y` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | the enum values are platform-neutral; the native key mapping lives in the host. |
| C2 | `MouseEvent::button` is `None` for a pure move; the coordinates are client-area pixels. |
| C3 | a window event only notifies; it does not create / destroy on the host's behalf. |
| C4 | the queries are pure virtual, a derived class reads the real window; `nativeHandle()` returns the platform handle. |
| C5 | this module and the base layer hold no platform header, `#ifdef` or window-manager call; a native window is created by a backend that implements the contract (2.5). |
| C6 | a render backend presents into the handle it is given and creates no window; `DevicePresentation::Probe` is the single exception in the tree today and is retired by `../backlog/window.md` `W2` (2.6). |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | a new key code does not change the `WindowContext` interface. |
| R2 | the event types are values and hold no window pointer. |
| R3 | `Close` is a notification; whether to close is the host's decision. |
| R4 | `postEvent()` is the only event exit. |
| R5 | a native handle that crosses a module boundary states its platform API; a bare `void*` is not enough once two libraries can create windows (2.7). |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | `window` depends only on `vn::Core` + `vn::Global`. |
| N2 | `WindowContext` does not create / destroy / poll / store a window. |
| N3 | with an empty native window each query returns its default. |
| N4 | the live surface of the module is the input vocabulary; `WindowContext`, `WindowEvent` and `exposed` have no production consumer today (6.3). |
| N5 | the owning window type does not exist yet: nothing in the tree may assume `vn::window` can create a window (`../backlog/window.md` `W2`). |

## 6. Caveats and Traps

### 6.1 Handle lifetime

- How it fails: after the host destroys the real window the derived wrapper still returns the old handle and the backend builds a surface from it.
- How to detect it: `nativeHandle()` is non-null after the window is destroyed, or the attach fails.
- How to prevent it: the host detaches the rendering surface before destroying the window; `WindowContext` does not own the handle.

### 6.2 Event translation stays in the host

- How it fails: a Qt / X11 / Win32 branch is pushed into `window` and the base layer is polluted by the platform.
- How to detect it: a platform header or an `#ifdef` appears in `window`.
- How to prevent it: the platform mapping stays in the host; `window` accepts only platform-neutral event values.

### 6.3 The contract has no consumer

- How it fails: `WindowContext`, `WindowEvent` and `exposed` are extended and documented as if a host implemented them, while the only implementation is a test double. Two input paths then coexist (`postEvent()` and `InputRouter::pushEvent`), and a change made in one is silently missing from the other.
- How to detect it: a search for `WindowContext` outside this module finds only `tests/test_window`; `postEvent()` has no caller in `src/`.
- How to prevent it: `../backlog/window.md` `W1` (a host implements it, or it is deleted); do not add a signal to the contract without that consumer, and do not "keep it warm" with a second test.

### 6.4 A bare handle across a platform boundary

- How it fails: a window created by Xlib is handed to a surface creator that expects xcb (or vice versa). Creation succeeds, the swapchain never presents, and the window stays black - no error is raised at the hand-off.
- How to detect it: the surface is created and the first frames never reach the present path; the backend logs a surface the device accepted but cannot acquire from.
- How to prevent it: the handle states its `NativeApi` (2.7, R5); the two ends refuse a mismatch instead of guessing.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | `window` creates / destroys / polls a window | the base layer provides the data context only; platform details belong to an implementation, which is a backend (2.5), never to this module. | — |
| D2 | `window` translates platform events | it would make base depend on Qt / X11 / Win32. | — |
| D3 | window state stored in `WindowContext` | a derived class can read the real window; a stored copy goes stale. | — |
| D4 | several event entries | external injection and test synthesis would fork; keep `postEvent()` only. | — |
| D5 | rename the module to `WindowBase` (the `iobase` pattern: target says Base, vocabulary stays the domain) | the name would be true for the wrong reason and would have to change back once the owning `Window` lands; the tree is mid-transition, and the debt is stated in 9.2 / 6.3 instead (`G6`, cost of a second rename). Reopen only if `W2` is dropped for good. | — |
| D6 | rename to `Winsys` | in a module whose reason to exist is platform neutrality, `Win` reads as Microsoft Windows; `sys` also competes with the sibling `vn::System`, and the tree spells its module words out (`IO`, `System`) (`G4`, `G6`). | — |
| D7 | rename to `WindowSystem` | "window system" means X11 / Win32 - the thing `D1` / `D2` exclude; and the Vulkan backend already has an internal class of that name that creates surfaces, so the tree would hold two `WindowSystem`s meaning different things (`G1`, `G4`). | — |
| D8 | keep window creation inside the render backend (today's `Probe` default) | the device would own a window it cannot describe, keep a second connection for it, and the backend would stop being interchangeable (`G1`, `G5`, `G10`); 2.6 states the rule it breaks. | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | a derived wrapper overrides the queries and forwards the live state | `tests/test_window/WindowTest.cpp` |
| T2 | an empty native window returns the defaults | same |
| T3 | `resized`/`key`/`mouse`/`scroll`/`windowEvent` dispatch through `postEvent()` | same |

## 9. Status and Evolution

### 9.1 Current Status

The vocabulary is live: `KeyCode` / `MouseButton` / `KeyEvent` / `MouseEvent` / `ScrollEvent` / `ResizeEvent` are produced by the hosts and consumed by `graphics` (`InputRouter::pushEvent` -> `CameraManipulator::onMousePress` / `onScroll` / `onKeyDown` / `onResize`) and by the GUI host. The contract (`WindowContext` with its signals, `WindowEvent`, `exposed`) is landed but unconsumed (6.3, `N4`); its own tests are the only user. Window creation does not exist: the host owns the window, and the Vulkan backend's `Probe` mode is the one place a window is created inside the framework (2.6).

### 9.2 Known Gaps and Backlog

1. **The contract has no consumer** (`W1`). `WindowContext`, `WindowEvent` and `exposed` are used only by `tests/test_window`; either a host implements and feeds them, or they are deleted. Until then, `N4` holds and 6.3 applies.
2. **Resize is stated three ways**: the `resized` signal, `WindowEvent{ type = Resize }` and `ResizeEvent` - the last one living in `InputEvent.hpp`, a window fact in an input header. One must win when the contract gets its consumer (`W1`).
3. **Window creation as a backend** (`W2`): an owning `Window` plus a factory contract here, one `window_backend_<platform>` plugin per platform (2.5), and the handle carrying its `NativeApi` (2.7). `DevicePresentation::Probe` - today a window owned by the Vulkan backend - then asks that contract instead (2.6).
4. **The name is a debt until `W2` lands** (6.3): `window` states the concept the module owns, and the owning type is part of that concept; renaming now would have to be undone with it (D5, D6, D7).
5. The earlier plan - "`RenderEngine` gains `setWindowContext()`, `CameraManipulator` subscribes to `WindowContext` events" - is obsolete: input already flows through `InputRouter::pushEvent`, and the contract has no such consumer. It is removed rather than left as a stale gap.

### 9.3 Compatibility and Migration

New code depends only on the `WindowContext` abstraction and its Signals; do not depend on a particular platform wrapper. The planned owning `Window` and the `NativeApi` value are backlog items, not API: nothing may be built against their names yet (9.2).

## 10. References

### 10.1 Code

- `src/base/window/sdk/vine/window/**`
- `src/base/window/src/WindowContext.cpp`
- `tests/test_window/WindowTest.cpp`
- `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp` (the `Probe` window and surface creation)
- `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp` (`DeviceDesc::native_handle`, `DevicePresentation`)
- `src/viz/graphics/sdk/vine/graphics/RenderArea.hpp` (the handle comparison the host asks)
- `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp` (the live input path)
- `src/fw/appfw/src/gui/SurfaceWindow.cpp` (the host window)

### 10.2 Documents and ADRs

- `.ai/design/graphics-architecture.md`
- `.ai/design/appfw-render-surface.md`
- `../backlog/window.md` (`W1`, `W2`)

### 10.3 External Sources

- the native event models of Qt / X11 / Win32 (the mapping lives in each host).
