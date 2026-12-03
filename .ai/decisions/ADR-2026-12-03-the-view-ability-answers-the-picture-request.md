# ADR-2026-12-03: the 3D-picture ability answers the request, not the widget

- Status: accepted and implemented (2026-12-03).
- Date: 2026-12-03
- Related: `../design/appfw-render-view.md` §2.2 / §2.10 / §4.1 / §9.3; `../design/appfw-app-hosts.md` §2.17;
  `ADR-2026-11-29-view-abilities-are-interfaces.md`; `DocumentViewTest`, `AppShellDisplayTest`.

## Background

`gui::View3D` is the ability a view derives when it presents a 3D picture (see
`ADR-2026-11-29-view-abilities-are-interfaces.md`). Its one method was `renderControl() const`, returning the
`RenderControl` widget. The display commands in `app_shell` therefore had to hold a QWidget to read or restate the
picture, and a headless host - which has the same request object but no widget - could not answer the ability at all.

The request itself is widget-free: `Viewer` owns the `PipelineRecipe` and the `ViewStyle`, builds the chain and
declares it on the area, and `RenderControl` is the Qt area (surface, input, layout) that owns the viewer and forwards
the request verbs. The ability handed out the layer the command does not need, and the layer it does need was
reachable only through it.

Three facts made that a boundary defect rather than a convenience:

1. A display command's job is "read the request, restate the request, ask for a frame" - all three are the `Viewer`'s
   (plus the area's frame request). The widget is an implementation detail of the GUI host.
2. `RenderControl` already has `viewer()` and `requestFrame()`; `renderControl()` added one indirection and made every
   command depend on Qt types.
3. `Viewer` and `ViewerOptions` carry no Qt type, so a headless host can hold the same request; only the ability's
   payload kept the seam GUI-bound.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. `View3D` answers `viewer()` + `requestFrame()` (chosen) | The ability states exactly what a command needs; no widget in the command path; a headless host can answer it | The view forwards two calls to its area; `View3D` changes, so every plugin that derives it is rebuilt (plugin ABI 20u) |
| B. Keep `renderControl()` (status quo) | No break | Commands depend on a QWidget; a headless picture is unreachable; the ability's payload contradicts its own contract (`G2` / `G14`) |
| C. `View3D` exposes `viewerOptions()` / `setRecipe()` / `setStyle()` itself (forwarding) | The command sees one object | A second spelling of the picture vocabulary on the view; two implementations can disagree about one request (`G1`) |
| D. `Viewer` gains `requestFrame()` and `View3D` returns only `Viewer*` | One method | Frame driving is the area's subject (surface, event loop, coalescing); the request object would become a second frame driver (`G14`) |
| E. Merge `View3D` and `Viewer` | One type | Different subjects and lifetimes: a view may host several panes and answers which one counts; a viewer belongs to one area and is used by hosts that have no `DocumentView` (`G1` / `G14`) |

## Decision

`gui::View3D` answers the picture, not the widget:

```cpp
class View3D {
public:
    [[nodiscard]] virtual raw_ptr<Viewer> viewer() const = 0;
    virtual void requestFrame() = 0;
};
```

`RenderControl` keeps its fast-layer forwards (`viewerOptions()` / `setRecipe()` / `setStyle()` / `setShadingMode()`)
for hosts that already hold the widget; the command layer uses `viewer()` and `requestFrame()` only. `Viewer` keeps the
request and its verbs; the frame request stays with the presentation (the area).

## Consequences

- Good: the display commands no longer name a `RenderControl`; the ability's payload is the request object, so the same
  ability can be answered by a headless host. `RenderControl::viewer()` and `requestFrame()` already existed, so no new
  mechanism was added.
- Bad / cost: `View3D` is an SDK interface, so this is a plugin API/ABI change (`VN_APPFW_PLUGIN_ABI_VERSION` 19u to
  20u); every view that derives it (`DemoView`, `ModelRenderView`, `RibbonProbeView`, `TwoPaneView`) is rebuilt. A
  concrete view whose own product's tests need the widget keeps a concrete accessor
  (`ModelRenderView::renderControl()`), which is not the ability.
- Trigger (when to reopen): a headless host that needs the ability but has no `DocumentView`; the Qt-free placement of
  `Viewer` / `ViewerOptions` / `View3D` (today under `appfw/gui`) is then the next question, and it is a move, not a
  redesign (backlog `T17`).
