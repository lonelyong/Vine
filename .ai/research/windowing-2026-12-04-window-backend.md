# A window backend for the `windowing` module (proposal)

> **Status**: draft
> **Last verified**: 2026-12-04
> **Scope**: the contract by which the framework can create a native window for rendering - an owning `Window`, a backend factory and registry, the native handle with its platform API, and how the render side consumes it. It decides no platform library and builds nothing.
> **Sources**: `src/base/windowing/sdk/vine/windowing/**`, `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp`, `src/plugins/gfx_backend_vk/src/shell/BackendFactory.cpp`, `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp`, `src/viz/graphics/sdk/vine/graphics/WindowPresentTarget.hpp`, `src/fw/appfw/src/gui/SurfaceWindow.cpp`, `.ai/design/windowing-design.md`, `.ai/design/graphics-sessions.md`.
> **Backlog**: `../backlog/windowing.md` `W2`

This is a research proposal, not the current contract. No public type, build target or runtime behaviour changes until it is accepted; the module's current design is `.ai/design/windowing-design.md`.

## 1. Overview

### 1.1 Problem and background

The `windowing` module owns the values every layer exchanges (`KeyEvent`, `MouseEvent`, `ScrollEvent`, `ResizeEvent`) and no window object. Three owners fill the gap today: the GUI host owns the real window (`appfw::gui::SurfaceWindow`), `graphics` receives a `void*` handle as device input (`DeviceDesc::native_handle`, `DevicePresentation::Handle`), and the Vulkan backend creates a window of its own for `DevicePresentation::Probe` - that enum's default - inside `WindowSystem::openOwnWindow()`.

That last fact is the trigger this proposal answers. A host without a window of its own (a tool, a headless-ish test host, a second render backend) has exactly two options today: let a specific render backend bring up a window it also owns, or write platform code in a host. Neither is the framework's contract, and both put "a window exists" in the wrong module.

The design page already states the rule (`windowing-design.md` 2.5 / 2.6 / 2.7): the concept lives in `windowing`, the implementation is a platform backend, and the handle carries its platform API. It does not state the surface. This document does.

### 1.2 Goals

- One owning `Window` type in the module, with the queries the render side needs and the event values the module already defines.
- Creation through a backend factory that a plugin implements and registers the way `gfx_backend_vk` registers a `RenderBackend` factory.
- A native handle that says which platform API it belongs to, so a surface creator can refuse a mismatch instead of producing a black window.
- The render side consumes a created window exactly as it consumes a host's: `DevicePresentation::Handle` plus `DeviceDesc::native_handle`.
- `DevicePresentation::Probe` retires into "ask the window backend for a window", and the backend stops creating one.

### 1.3 Non-goals

- No platform header or platform call in `windowing` or any other base module.
- No toolkit integration: a Qt host keeps creating its own window; the backend is for hosts that have none.
- No decision between Xlib / xcb / Win32 / Cocoa here; a backend states one, and the registry accepts another backend later.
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

class VN_WINDOW_API Window : public Object, public RefCounted<Window> {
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

This is the deleted `WindowContext` with an owner: the read-only queries and the Signals survive as `Window`'s interface, and the type that was missing - the one that creates and destroys - is what makes them meaningful. The type is not resurrected as a second interface: a caller that only reads takes `raw_ptr<Window>` or `raw_ptr<const Window>`, which is the repo's borrowed spelling, so no parallel read-only base exists (`G1`).

### 2.3 The backend factory and its registry

```cpp
// vine/windowing/WindowBackend.hpp
struct WindowBackendInfo {
    String id;        // "xcb", "win32", "cocoa" - what a host configures
    String name;      // display name
};

struct WindowCreateResult {
    intrusive_ptr<Window> window;   // null when the backend refused
    String                reason;   // why it refused; empty when `window` is set
};

class VN_WINDOW_API WindowBackend {
  public:
    virtual ~WindowBackend() = default;
    virtual WindowBackendInfo info() const = 0;
    virtual WindowCreateResult create(const WindowOptions& options) = 0;
};

// A static registrar in the plugin, the shape RenderBackendRegistry already uses
// (gfx_backend_vk/src/shell/BackendFactory.cpp).
class WindowBackendRegistry {
  public:
    template <typename TBackend> using Registrar = /* same pattern as RenderBackendRegistry */;
    static WindowBackend* find(const String& id);          // borrowed, or null
    static std::vector<WindowBackendInfo> available();     // for a config page / --list
};
```

Why a registry in this module and not in appfw: the factory is a platform-neutral contract, and the registrar is a static inside the backend plugin, so the module depends on neither appfw nor a plugin loader (`G2`). Selection is the host's: a host names a backend id the way it names a render backend, and a host that never creates a window never touches the registry.

Why `WindowCreateResult` rather than `bool` + out-parameter: the repo's failure shape is "the value, or the sentence that says why there is none" (`ModelFileRead`, `IoError`); a `bool` would leave the reason in a log.

### 2.4 How the render side consumes it

The data path does not change, only where the handle came from:

```
host-owned:   SurfaceWindow::nativeHandle()  -> DeviceDesc::native_handle  -> backend.createSurfaceTarget / Handle device
backend-owned: WindowBackend::create(...)    -> Window::nativeHandle()      -> the same DeviceDesc
```

- `DeviceDesc::native_handle` becomes a `NativeWindowHandle` (breaking, one batch with the backend), and the backend refuses an API it cannot create a surface for instead of guessing (`windowing-design.md` 2.7, `R5`).
- `WindowPresentTarget::setWindowHandle` keeps its rule "the window is part of the device's creation input"; it takes the tagged handle for the same reason.
- `DevicePresentation::Probe` becomes "ask the selected window backend for a `Window`, then present through its handle". The backend's `WindowSystem::openOwnWindow()` / `ownWindow()` / `closeOwnWindow()` and the second Xlib connection retire with it (`windowing-design.md` 2.6, `D8`). What remains in the backend is surface creation only, which is also why its internal class should stop calling itself `WindowSystem` (`windowing-design.md` `D7`).

### 2.5 Lifetime and teardown

- The owner holds `intrusive_ptr<Window>`. The window outlives every device that presents into it: destroy order is surfaces -> devices -> window, and a host that destroys the window first sees the backend's surface creation fail, not a crash.
- `requestClose()` never destroys: it raises `closeRequested`, and the owner decides. A platform-initiated close (title-bar X) follows the same path.
- The handle is borrowed wherever it crosses a boundary: `nativeHandle()` returns a value copy, and nothing in `graphics` stores a pointer into the window.
- The backend keeps no global state beyond its registrar; a `Window` owns its platform resources and releases them in its destructor.

### 2.6 Threading and the event pump (open)

The invariant "the host decides when events are delivered" is today satisfied because the host owns both the window and its event loop. For a framework-created window it raises the one question this proposal does not settle:

- Option A: the backend exposes `Window::processEvents()` and the owner pumps it from its own loop. The rule survives verbatim; the cost is that every owner of a created window writes a pump.
- Option B: the backend runs the platform loop on a thread and marshals the values; it contradicts the current rule and the repo's "no user code under a lock" discipline for the callbacks.
- Option C: selection is restricted to hosts that already pump a platform loop (the same loop the backend can hook). That covers the realistic cases - a GLFW/SDL host, a plugin inside a Qt host - and leaves "no host loop at all" refused with a sentence rather than a second thread.

The recommendation is C with A as the escape hatch (a `Window` may expose `processEvents()` for a host that has no loop of its own); it is listed as an open question because it changes the contract's shape.

## 3. What this changes today

- The module gains sources again: the registry, `WindowBackend` and the `Window` interface are out-of-line symbols, so `VN_WINDOW_API` returns for those types (the event values stay annotation-free and header-only).
- `vn::Windowing` stops being an INTERFACE target. Nothing else about it moves.
- The deleted `WindowContext` does not return under its old name: its queries become `Window`'s, and its Signals become `Window`'s.
- `gfx_backend_vk` loses the probe window; a window backend plugin is added per platform (`window_backend_xcb` / `window_backend_win32`), declaring itself the way `gfx_backend_vk` does.
- `.ai/design/windowing-design.md` 2.5-2.7 stay as the rules; this proposal's decisions move there once accepted.

## 4. Costs

- One new module-level ABI (`Window`, `WindowBackend`, the registry), where today the module has none.
- A tagged handle is a breaking change to `DeviceDesc`, `WindowPresentTarget` and every backend that creates a surface - one batch, not an incremental step.
- A platform backend is new platform code: Xlib or xcb on Linux, one file per platform behind the same factory (`WindowSystem::createArea` is the existing precedent for "one file each, selected in one place").
- The pump question must be answered before the first backend lands, or the first host will answer it by accident.

## 5. Open questions

1. The event pump (2.6): C with A, or A outright?
2. Does `WindowOptions` need a `parent` handle for embedding (a child window inside a host)? No consumer today; leave it out until one appears.
3. Where is the backend id configured - `AppConfig` (next to the render backend) or the product? The render side's answer is `AppConfig`; mirroring it keeps one place for "which backend".
4. Should the registry live in `windowing` or in `appfw`? The proposal says `windowing` because the contract is platform-neutral; a host that wants "the one configured backend" still resolves it in its own configuration.
5. Does a created window need a `resize` the *render* side drives (swapchain-first resize), or is the platform the only source of size changes? Today `SurfaceWindow` drives the size and the view follows; the proposal keeps the platform as the source.

## 6. References

### 6.1 Code

- `src/base/windowing/sdk/vine/windowing/InputEvent.hpp`, `KeyCode.hpp`, `MouseButton.hpp` (the values a created window emits)
- `src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp` (`openOwnWindow`, `createArea`, the two connections)
- `src/plugins/gfx_backend_vk/src/shell/BackendFactory.cpp` (the registrar shape to mirror)
- `src/viz/graphics/sdk/vine/graphics/RenderDevice.hpp` (`DeviceDesc::native_handle`, `DevicePresentation`)
- `src/viz/graphics/sdk/vine/graphics/WindowPresentTarget.hpp` (`setWindowHandle`, `nativeHandle`)
- `src/fw/appfw/src/gui/SurfaceWindow.cpp` (the host window this proposal does not replace)

### 6.2 Documents

- `.ai/design/windowing-design.md` 2.5 / 2.6 / 2.7, `D5`-`D9`, 9.2
- `.ai/design/graphics-sessions.md` (device presentation and the handle input)
- `.ai/backlog/windowing.md` `W2`
