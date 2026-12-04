# Window creation for the `windowing` module (proposal)

> **Status**: draft
> **Last verified**: 2026-12-04
> **Scope**: the contract by which the framework can create a native window for rendering - an owning `Window`, one `createWindow()` factory implemented by the module's platform half, the native handle with its platform API, and how the render side consumes it. It decides no platform library and builds nothing.
> **Sources**: `src/base/windowing/sdk/vine/windowing/**`, `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp`, `src/base/crash/CMakeLists.txt` (the platform-half precedent), `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp`, `src/viz/graphics/sdk/vine/graphics/WindowPresentTarget.hpp`, `src/fw/appfw/src/gui/SurfaceWindow.cpp`, `.ai/design/windowing-design.md`, `.ai/design/graphics-sessions.md`.
> **Backlog**: `../backlog/windowing.md` `W2`

This is a research proposal, not the current contract. No public type, build target or runtime behaviour changes until it is accepted; the module's current design is `.ai/design/windowing-design.md`, and the plugin-versus-platform-half decision is `ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md`.

## 1. Overview

### 1.1 Problem and background

The `windowing` module owns the values every layer exchanges (`KeyEvent`, `MouseEvent`, `ScrollEvent`, `ResizeEvent`) and no window object. Three owners fill the gap today: the GUI host owns the real window (`appfw::gui::SurfaceWindow`), `graphics` receives a `void*` handle as device input (`DeviceDesc::native_handle`, `DevicePresentation::Handle`), and the Vulkan backend creates a window of its own for `DevicePresentation::Probe` - that enum's default - inside `WindowSystem::openOwnWindow()`.

That last fact is the trigger this proposal answers. A host without a window of its own (a tool, a headless-ish test host, a second render backend) has exactly two options today: let a specific render backend bring up a window it also owns, or write platform code in a host. Neither is the framework's contract, and both put "a window exists" in the wrong module.

The design page already states the rule (`windowing-design.md` 2.5 / 2.6 / 2.7): the concept lives in `windowing`, the implementation is a platform half of the module, and the handle carries its platform API. It does not state the surface. This document does.

### 1.2 Goals

- One owning `Window` type in the module, with the queries the render side needs and the event values the module already defines.
- Creation through one factory, `createWindow()`, whose implementation is the module's platform half - one file per OS, chosen at build time, macOS a placeholder (`ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md`).
- A native handle that says which platform API it belongs to, so a surface creator can refuse a mismatch instead of producing a black window.
- The render side consumes a created window exactly as it consumes a host's: `DevicePresentation::Handle` plus `DeviceDesc::native_handle`.
- `DevicePresentation::Probe` retires into "ask `windowing::createWindow()` for a window", and the render backend stops creating one.

### 1.3 Non-goals

- No platform header or platform call in a `windowing` HEADER: the platform half is a `.cpp` per OS (2.3).
- No toolkit integration: a Qt host keeps creating its own window; the module's own window is for hosts that have none.
- No decision between Xlib / xcb / Win32 / Cocoa here; the platform half states one per OS, and a second window server on one OS (Wayland) would be another file, not a registry entry.
- No second event vocabulary: a created window emits the module's existing values, never a platform event.
- No window-manager features (decorations, taskbar policy, multi-monitor placement) in the first round.

## 2. Proposed surface

The names below are a proposal; nothing here exists in the tree.

### 2.1 The handle carries its platform API

```cpp
// vine/windowing/NativeWindowHandle.hpp
enum class NativeApi : std::uint8_t { None, Xcb, Xlib, Win32, Cocoa, Wayland };

struct NativeWindowHandle {
    void*     value{ nullptr };              // HWND / xcb_window_t / NSWindow* / wl_surface*
    NativeApi api{ NativeApi::None };        // which library may interpret `value`

    bool isValid() const noexcept { return value != nullptr && api != NativeApi::None; }
};
```

Why both fields (`windowing-design.md` 2.7): the Vulkan backend holds an xcb connection for the surface and an Xlib display for its probe window, and picks `vkCreateXcbSurfaceKHR` / `vkCreateWin32SurfaceKHR` by platform. A bare `void*` works only while one library owns both ends; the tag makes the pairing checkable, and the failure it prevents (surface accepted, swapchain never presents) raises no error today.

### 2.2 `Window` - the owning type

```cpp
// vine/windowing/Window.hpp
struct WindowOptions {
    String title;
    int    width{ 0 };        // client area, pixels
    int    height{ 0 };
    bool   resizable{ true };
    bool   visible{ true };
};

class VN_WINDOWING_API Window : public Object, public RefCounted<Window> {
  public:
    virtual NativeWindowHandle nativeHandle() const = 0;
    virtual int     width() const = 0;         // client area, pixels
    virtual int     height() const = 0;
    virtual bool    isVisible() const = 0;
    virtual String  title() const = 0;

    virtual void setTitle(const String& title) = 0;
    virtual void resize(int width, int height) = 0;
    virtual void show() = 0;
    virtual void hide() = 0;
    /// Asks the platform to close. The owner still holds the window until it drops the pointer;
    /// `closeRequested` is what a user's close button raises, so it never destroys anything.
    virtual void requestClose() = 0;

  public:
    Signal<int, int>            resized;          // client area, pixels
    Signal<int, int>            moved;            // screen position
    Signal<>                    closeRequested;   // the platform asked; the owner decides
    Signal<>                    focusIn;
    Signal<>                    focusOut;
    Signal<const KeyEvent&>     key;
    Signal<const MouseEvent&>   mouse;
    Signal<const ScrollEvent&>  scroll;
};
```

This is the deleted `WindowContext` with an owner: the read-only queries and the Signals survive as `Window`'s interface, and the type that was missing - the one that creates and destroys - is what makes them meaningful. The type is not resurrected as a second interface: a caller that only reads takes `raw_ptr<Window>` or `raw_ptr<const Window>`, which is the repo's borrowed spelling, so no parallel read-only base exists (`G1`). The class is abstract because the platform half implements it (`X11Window` / `Win32Window` in `src/`), not because a host may implement a window of its own: there is one implementation per OS, and it is selected at build time.

### 2.3 One factory, implemented by the platform half

```cpp
// vine/windowing/Window.hpp
struct WindowCreateResult {
    intrusive_ptr<Window> window;   // null when the platform refused
    String                reason;   // why it refused; empty when `window` is set
};

/// Creates the native window this OS serves; `window` is null and `reason` says why when it cannot.
VN_WINDOWING_API WindowCreateResult createWindow(const WindowOptions& options = {});
```

- **What**: one free function. Its implementation is one file per OS compiled into the module - `src/WindowX11.cpp`, `src/WindowWin32.cpp`, `src/WindowCocoa.cpp` - with CMake compiling the host's file and marking the others `HEADER_FILE_ONLY` (`src/base/crash/CMakeLists.txt` does exactly this for `CrashWindowWin.cpp` / `CrashWindowX11.cpp`). Each file defines the subclass that `createWindow()` returns.
- **Why not a backend registry** (`ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md`): a window API is fixed by the operating system, so a registry would offer a choice no machine can make (`G8`); the only plugin loader in the tree is `appfw`'s, and `base` may not depend on it (`G2`), so the registrar would either need a host to have loaded the DSO or a second loader inside `base` (`G7`); the tree already adds a platform with one file and one CMake branch (`base/crash`, `WindowSystem.cpp`), which is the whole of `G9` here.
- **Why `WindowCreateResult` rather than `bool` + out-parameter**: the repo's failure shape is "the value, or the sentence that says why there is none" (`ModelFileRead`, `IoError`); a `bool` would leave the reason in a log.
- **Boundary**: the header names no platform type and includes no platform header; the platform file includes `<windows.h>` or declares the Xlib entry points itself; the module links no platform library (see 2.7). A host that never creates a window never calls `createWindow()`, and nothing else in the module touches the platform half.

### 2.4 How the render side consumes it

The data path does not change, only where the handle came from:

```
host-owned:   SurfaceWindow::nativeHandle()  -> DeviceDesc::native_handle  -> backend.createSurfaceTarget / Handle device
module-owned: createWindow(...)              -> Window::nativeHandle()      -> the same DeviceDesc
```

- `DeviceDesc::native_handle` becomes a `NativeWindowHandle` (breaking, one batch with the platform half), and the backend refuses an API it cannot create a surface for instead of guessing (`windowing-design.md` 2.7, `R5`).
- `WindowPresentTarget::setWindowHandle` keeps its rule "the window is part of the device's creation input"; it takes the tagged handle for the same reason.
- `DevicePresentation::Probe` becomes "ask `windowing::createWindow()`, then present through its handle". The backend's `WindowSystem::openOwnWindow()` / `ownWindow()` / `closeOwnWindow()` and the second Xlib connection retire with it (`windowing-design.md` 2.6, `D8`). What remains in the backend is surface creation only, which is also why its internal class should stop calling itself `WindowSystem` (`windowing-design.md` `D7`).

### 2.5 Lifetime and teardown

- The owner holds `intrusive_ptr<Window>`. The window outlives every device that presents into it: destroy order is surfaces -> devices -> window, and a host that destroys the window first sees the backend's surface creation fail, not a crash.
- `requestClose()` never destroys: it raises `closeRequested`, and the owner decides. A platform-initiated close (title-bar X) follows the same path.
- The handle is borrowed wherever it crosses a boundary: `nativeHandle()` returns a value copy, and nothing in `graphics` stores a pointer into the window.
- The platform half keeps no global state; a `Window` owns its platform resources and releases them in its destructor. (The X11 half keeps the library handles it resolved with `dlopen` on the window's own display, and unloads them with it.)

### 2.6 Threading and the event pump (open)

The invariant "the host decides when events are delivered" is today satisfied because the host owns both the window and its event loop. A module-created window breaks that coincidence on X11, and the proposal's recommendation changes because of it:

- Option A: the `Window` exposes `processEvents()` and the owner pumps it from its own loop. The rule survives verbatim; the cost is that every owner of a created window writes a pump (one call per iteration, or a Qt timer).
- Option B: the platform half runs the platform loop on a thread and marshals the values; it contradicts the current rule and the repo's "no user code under a lock" discipline for the callbacks.
- Option C: hook the host's existing platform loop. This works on Win32 - the window is on the host's thread and its `GetMessage` loop already dispatches `WndProc` - but NOT on X11: the window lives on a display connection the module opened, and only `XNextEvent` on that connection delivers its events; a Qt or GLFW loop pumps its own connection instead. C therefore means the *host's* connection must be handed in, which is the embedding case (open question 2), not a general answer.

The recommendation is **A for the first implementation**, with a note that a host which already owns a Win32 loop reaches the same result by pumping nothing (the `WndProc` arrives through its queue). It stays an open question because it fixes the contract's shape.

## 3. What this changes today

- The module gains sources: `createWindow()` and the `Window` interface are out-of-line symbols, so `VN_WINDOWING_API` returns for those types (the event values stay annotation-free and header-only).
- `vn::Windowing` stops being an INTERFACE target and depends on `vn::Core` (`Object` / `RefCounted` / `Signal`). It links no platform library: the X11 half resolves `libX11` with `dlopen`, as `WindowSystem` already does.
- The deleted `WindowContext` does not return under its old name: its queries become `Window`'s, and its Signals become `Window`'s.
- `gfx_backend_vk` loses the probe window and its Xlib half; no plugin, no plugin domain and no ABI revision is added anywhere.
- `.ai/design/windowing-design.md` 2.5-2.7 state the rules; this proposal's surface moves there once it is built.

## 4. Costs

- One new module-level ABI (`Window`, `createWindow()`), where today the module has none, and platform `.cpp` files in a base module - the one boundary `C5` now draws rather than forbids.
- A tagged handle is a breaking change to `DeviceDesc`, `WindowPresentTarget` and every backend that creates a surface - one batch, not an incremental step.
- The platform half is new platform code: Xlib on Linux, Win32 next, Cocoa a placeholder (`WindowSystem::createArea` is the existing precedent for "one file each, selected in one place").
- The pump question must be answered before the first platform half lands, or the first host will answer it by accident.

## 5. Open questions

1. The event pump (2.6): A is the recommendation; confirm it against the first host that creates a window.
2. Does `WindowOptions` need a `parent` handle for embedding (a child window inside a host's native window, and with it the host's connection)? No consumer today; leave it out until one appears - it is also what Option C would need.
3. Does a created window need a `resize` the *render* side drives (swapchain-first resize), or is the platform the only source of size changes? Today `SurfaceWindow` drives the size and the view follows; the proposal keeps the platform as the source.
4. A backend id and a registry were dropped (`ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md`); the reopen trigger is two window servers selected at run time, or a provider outside this tree.

## 6. References

### 6.1 Code

- `src/base/windowing/sdk/vine/windowing/InputEvent.hpp`, `KeyCode.hpp`, `MouseButton.hpp` (the values a created window emits)
- `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp` (`openOwnWindow`, `createArea`, the two connections)
- `src/base/windowing/src/WindowX11.cpp` / `WindowWin32.cpp` / `WindowCocoa.cpp` (the platform half this proposal adds)
- `src/base/crash/CMakeLists.txt` (one file per platform, the others `HEADER_FILE_ONLY` - the shape to mirror)
- `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp` (`DeviceDesc::native_handle`, `DevicePresentation`)
- `src/viz/graphics/sdk/vine/graphics/WindowPresentTarget.hpp` (`setWindowHandle`, `nativeHandle`)
- `src/fw/appfw/src/gui/SurfaceWindow.cpp` (the host window this proposal does not replace)

### 6.2 Documents

- `.ai/design/windowing-design.md` 2.5 / 2.6 / 2.7, `D5`-`D10`, 9.2
- `ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md` (why there is no registry)
- `.ai/design/graphics-sessions.md` (device presentation and the handle input)
- `.ai/backlog/windowing.md` `W2`
