# ADR-2026-12-04: a window is a platform half of `windowing`, not a registered plugin

- Status: Accepted (it revises the `WindowBackend` registry section of the proposal; git holds that draft)
- Date: 2026-12-04
- Related: `../design/windowing-design.md` (2.5, `C5`, `C6`, `N1`, `D10`)

## Background

The proposal for `W2` - the owning `Window` the `windowing` module is named after - put the implementation behind a
factory **registry**: a `WindowBackend` contract plus `WindowBackendRegistry`, one `window_backend_<platform>` plugin
per operating system, registering the way `gfx_backend_vk` registers a `RenderBackend`. Before the first line of
window code is written, ask whether that indirection earns its keep.

Three facts decide the question, all read from the tree:

1. **Nothing selects a window API at run time.** A render API is a product decision - `vk` today, `vsg` beside it, a
   third party tomorrow - with several live implementations and a settings page, which is why
   `RenderBackendRegistry` exists (`src/viz/graphics/sdk/vine/graphics/RenderBackendRegistry.hpp`). A window API is a
   property of the operating system the binary runs on: `WindowBackendRegistry::find(id)` would be a lookup with
   exactly one reachable answer per machine (`G8`).
2. **The only plugin loader in the tree lives in `appfw`.** `PluginManager` scans the plugin roots, checks
   `VN_APPFW_PLUGIN_ABI_VERSION`, resolves dependencies and loads the modules. `windowing` is a `base` module and may
   not depend on `appfw` (`G2`). A registry in `windowing` would therefore need either a back edge to whichever host
   happened to load the DSO - the registrar only runs inside a module someone else loaded - or a second plugin loader
   in `base` (`G7`). The one implementation that exists today, `WindowSystem::openOwnWindow()`, needs neither.
3. **The tree already adds a platform the chosen way, twice.** `src/base/crash` compiles `CrashWindowWin.cpp` or
   `CrashWindowX11.cpp` and links X11 only for the executable that draws the dialog; `WindowSystem.cpp` carries one
   implementation per platform behind the platform gate. In both, a new platform is one file and one CMake branch -
   which is the whole of what `G9` asks for here.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. `WindowBackend` registry plus one `window_backend_<platform>` plugin per OS (the draft) | a new OS is a plugin; a host could pick an implementation by id | a plugin domain and an ABI version for a capability that cannot be absent; the registrar runs only if some host loaded it (a `G2` back edge in practice); a runtime "no backend found" failure state with no real answer; an id every host carries where the OS is the only answer (`G7`, `G8`) |
| B. one platform file per OS compiled into `windowing`, selected by CMake, macOS a placeholder (chosen) | no registry, no id, no plugin, no loader dependency; the shape `base/crash` and `WindowSystem` already use; the contract stays platform-neutral and the module links no platform library (X11 resolved with `dlopen`, as `WindowSystem` does) | platform `.cpp` files live in a base module (the public headers stay platform-free); a new OS arrives with a release, not with a file drop |
| C. keep the probe window inside the render backend (status quo) | nothing new | the device owns a window it cannot describe, keeps a second X connection, and stops being interchangeable (`G1`, `G5`, `G10`; `windowing-design.md` 2.6, `D8`) |

## Decision

1. **The contract is platform-neutral and lives in `windowing`'s SDK**: `Window`, `WindowOptions`,
   `WindowCreateResult`, `NativeWindowHandle`, and one factory, `createWindow(const WindowOptions&)`.
2. **The implementation is a platform half of the module**: one file per OS under `src/` (`WindowX11.cpp`,
   `WindowWin32.cpp`, `WindowCocoa.cpp`), the active one chosen by CMake and the others marked `HEADER_FILE_ONLY` (the
   `base/crash` precedent). No registry, no backend id, no `window_backend_*` target.
3. **macOS is a placeholder that refuses with a sentence**: it compiles, and `createWindow()` answers
   `{ nullptr, "no window backend is served on this platform yet" }` - the shape `WindowSystem::open()` already uses
   on Apple. An honest run-time refusal, not an `#error`: a platform that only wants the vocabulary must still build.
4. **No platform library is linked.** The X11 half resolves its entry points with `dlopen` (`xcb` for the surface,
   Xlib for the window), as `WindowSystem` documents; so `vn::Windowing` stays loadable on a headless machine and
   "no display" is a sentence, not a loader error (`G10`).
5. **The decision is reversible without an API break.** If a runtime-varying need ever appears - X11 and Wayland
   selectable in one binary, or a window provider outside this tree - a registry is added in front of the same factory
   function; `Window`, `WindowOptions`, `WindowCreateResult` and the handle do not change. The reverse move would cost
   a plugin domain and an ABI revision, so the cheap direction is the one to start with (`G8`, `G9`).

## Consequences

- Good: the module gains a window without gaining a plugin system, an ABI-versioned domain or a configuration key.
  One owner for the word "window" (`G1`), no extension point without a consumer (`G8`), and the shape the tree already
  uses for platform code (`G6`).
- Bad / cost: `windowing` stops being header-only and gains platform `.cpp` files in the base layer; a platform's
  window code cannot be replaced at run time.
- The design constraint `C5` ("the base layer holds no platform header, `#ifdef` or window-manager call") is
  narrowed rather than withdrawn: the SDK holds none, the module's `src/` holds exactly one per OS, and the module
  still links no platform library.
- Trigger (when to reopen): (1) two window servers must be selected at run time in one binary; (2) a window provider
  outside this tree must plug in without a rebuild. Both reopen the registry question, not the `Window` contract.

> **Correction 2026-12-05**: the implementation this ADR names as it stood (`WindowSystem::openOwnWindow()`) was
> retired when `W2`'s remaining half landed - the `Probe` window is now `windowing::createWindow()`'s, owned and
> pumped by the device. The decision (a platform half, not a registry) is unchanged; the current fact is
> `../design/windowing-design.md` 2.6.
>
> **Correction 2026-12-05 (later)**: the backend's `WindowSystem::open()` is retired as well. Each surface connection
> is opened on first use by `WindowSystem::createArea`, for the API the handle names, so the class holds the surface
> services and opens only what a window needs; the sentence above about the shape it used to have is kept as the
> record of that date. The decision is unchanged; the current fact is `../design/windowing-design.md` 2.7.
