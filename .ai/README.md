# .ai/ — the AI-facing directory

Repo-versioned knowledge for AI assistants and the team. `docs/guides/` is user documentation; design
pages and notes live here. Closed, explicitly-not-doing and superseded material is not kept in the tree
(look in git when you need it): only the current design, the decision records, open backlog items and
module notes stay.

**The index is machine-checked** (`scripts/check_ai_docs.py`): every `.md` under `.ai/` must be named
here, and every name here must exist. **No count appears in this file** (review 42 `F7`): a number nothing
recomputes drifts, so the index states membership only - `check_design_docs.py` prints the real totals on every run.
**Writing**: conclusion first, history below; a current section that names something absent carries
`<!-- drift-ok -->`.

**Layers**: `design/` states **what is** (current, undated); `decisions/` states **why it is** (ADRs,
immutable dates); `backlog/` holds **what is not done and what would trigger it**; `memory/` holds
short facts; `bugs/` is one file per incident. History belongs to git; it does not go into `design/`.

**Directory split**: `src/<layer>` holds **libraries**; `src/apps/<product>` holds **installable
applications** (`src/apps/vntest` → `vntest`, `src/apps/meshstudio` → `meshstudio`);
`tools/<name>` holds **non-installed developer tools**
(`tools/urdf2vine`); `tests/` holds the suites. An executable is not automatically a product: a
module's own process half (e.g. `src/base/crash/handler`'s `CrashHandler.exe`) stays in the module and
does not move into `src/apps/`.

## design/ — the living design

Every design page has the same shape: **one-line purpose → design points (2.x) → features (F#) →
public interface → caveats (N#) → rejected options (D#, one line + ADR link) → acceptance (T#) →
related documents**.

**graphics / vk / vsg**
- `graphics-architecture.md` — layering, device/window/engine/chain/view, a frame and scheduling.
- `graphics-navigation.md` — the viewpoint and the picture: the manipulator's state model, one zoom (the wheel is a factor), the orthographic window as the parallel picture's scale, the three navigation metaphors (turntable, trackball, first person), the pointer's pixel, the world conventions.
- `graphics-interaction.md` — the view's input protocol: press arbitration and capture, the `Tool` activation/gesture/cancel lifecycle, the one `Picker`, the view-chrome rectangle precedence, and why `appfw::UserIO` is the text channel and not this one.
- `graphics-view-cube.md` — the interactive top-right ViewCube: 26-cell table, HUD content/hit test, input-only `ViewInputRegion`, view-attached `ViewNavigationChrome` + `ViewNavigation`, `ViewOrientation`/`orientTo`, terminal depth-only HUD pass, and `Viewer` per-view composition.
- `graphics-scene.md` — nodes, state, collection, layers, view context, picking.
- `graphics-geometry.md` — channels, `Primitive`, instancing, revision, bounding boxes, storage and sharing; mesh triangle identity (`triangleCount()` / `triangleAt()`) and the triangle-tree cache (F32).
- `graphics-rendering.md` — targets, MSAA, image sources, colour, shading, shadows.
- `graphics-content-lifecycle.md` — content release and cache policy.
- `graphics-frame-pipeline.md` — the frame pipeline: content → snapshot → derive → execute, four one-way layers, 8 nouns / 3 verbs, `C1–C12` / `R1–R39` / `I1–I7` / `N1–N10` / `P1–P11` / `D1–D11` / `T1–T34`, a landing status per feature, and how the takeover was staged (§9.3).
- `vsg-backend.md` — **record (retired 2026-11-23)**: the reference backend's architecture / class diagram / contracts / keys and state / pitfall index / gates; the facts that still matter are in `vk-backend.md`.
- `vsg-pitfalls.md` — **record (retired 2026-11-23)**: the reference backend's P1–P82 pitfall table, grouped by nine risk domains; the traps that outlived it are in `vk-backend.md` §6.
- `graphics-shader-params.md` — the shading-parameter ABI: five blocks, one declaring owner each, GLSL deduplicated, names only at wiring time.
- `graphics-material.md` — material: metallic-roughness PBR, texture sets, asset/instance, both paths agree.
- `graphics-sessions.md` — the implementation design of device and session: a session is a frame driver (not a window); the frame-head snapshot keeps the record path lock-free; residency has three states (publish or withdraw, a race copies); targets are claimed per frame; cross-session retirement reuses `SubmissionTimeline` + `RetirementQueue`; §3.1.9 is the device's lock table. The implementation of backlog `T48`.
- `graphics-threading.md` — the threading model (**living**): the content side publishes one immutable snapshot with `publish()` and the engine half only reads it; each of the two threads has one writer, the only payloads that cross the boundary are "the published value" and "the completion report", and the bytes are polled through two atomic revisions; the surface belongs to the content thread and the swapchain to the engine thread, and parallelism lives only in the pure values of the derive layer.
- `vk-backend.md` — **the normative design of `gfx_backend_vk` (direct Vulkan)**: session / one frame / targets / content / memory pool / pipeline cache, `F1–F15` / `C1–C9` / `R1–R6` / `N1–N7` / `P1–P15` / `D1–D6` / `T1–T9`; §9.2 is its gap list.

**appfw**
- `appfw-startup-phases.md` — the three startup beats and the startup worker thread.
- `appfw-startup-splash.md` — the splash frame and startup progress.
- `appfw-window-background.md` — the window background rule (`WindowBackgroundRule`): the colour a top-level window's native surface shows from first exposure, the Windows erase-background fill that keeps it, and the surfaces it leaves alone.
- `appfw-render-surface.md` — render-surface lifetime and the platform fallback.
- `appfw-render-view.md` — the render-view design (four-layer API, recipes belong to the chain, input routing, shading modes, the picture background following the window palette and `GuiApplication::theme_changed`, and the right-click context menu built from a generic GUI menu populated by product entries).
- `appfw-command-manager.md` — CommandManager.
- `appfw-command-arguments.md` — command arguments: the declared parameter model (kinds, parameter sets, typed values), the one validator behind every invocation entry, prompting / help / completion and the canonical replayable record.
- `appfw-command-constraints.md` — a parameter's declared value domain (grapheme length, whole-string pattern, numeric interval), the one check at the funnel, the one expectation phrase, and the boundary that keeps document- and algorithm-dependent rules out of the declaration.
- `appfw-eventbus.md` — EventBus.
- `appfw-plugin-system.md` — the plugin system (disable and uninitialise included; one manager per process; command attribution per registration).
- `appfw-config.md` — the configuration subsystem.
- `appfw-progress.md` — ambient progress (`ProgressHost`): one foreground slot with its background role, the value snapshots presenters read, and the presenters themselves (status bar bar, headless console, task list).
- `appfw-selection.md` — selection mechanics in `appfw`: `SelectionMode` and shared modifier mapping, domain layouts/retention groups and the active-domain state machine, deterministic sparse/dense selection sets, the generic change delta, the `SelectionDomains`/`SelectionSummary` view abilities and the shared selection presenter's right-side mode action item and left-side summary readout item, and the boundary that keeps selection content/identity in product views while picking stays in `graphics`.
- `appfw-userio.md` — UserIO.
- `appfw-console.md` — the console panel's output-view context menu, its entry provider hook, and the shell's console log routing (`ConsoleLogRouter`, `logging.console_level` and the level submenu).
- `appfw-document-model.md` — the document model (identity + lifetime + type registration and its content payload, document source and storage medium, registered document formats - the open door and save facts of a type -, the framework's open flow and the save-as dialog).
- `appfw-format-read-parameters.md` — per-open read parameters of a document format: static declaration and runtime defaults provider, one preparation snapshot per open, canonical values to the worker read, the generated form prompt in `open_document`, and silent programmatic/reload paths.
- `appfw-close-and-quit.md` — closing a document and quitting the application: one gate per act (the document close gate, and a window close gate a product installs to ask its quit question), a refusal that reaches the initiator and is presented through `UserIO`, a command that closes its own target after its frame, the two-phase quit (request then bounded teardown), the unattended answer (`QuitPolicy`: cancel the work or wait for it, with a truthful exit code), and the traps (the self-blocking close command, a refusal that looks like nothing happened, a question with no place to be asked, `WaitForWork` outliving the caller).
- `appfw-ribbon.md` — Ribbon identity/roles/placement: id, role, placement, the drop zone and order resolution, plus the `RibbonComboBox` value-picker control.
- `appfw-command-binding.md` — a command entry's display state (enabled / target requirements / tooltip description / checked provider), the generic GUI menu (`Menu`) whose command entries stay `RibbonAction` views, policy filtering and refusal presentation, and the product-installed window shortcut over a command-bound action.
- `appfw-backstage.md` — the application-button event, menu versus Backstage, the top-level overlay window and page navigation.
- `appfw-recent.md` — recent documents and the last directory: the two Application services (`RecentDocuments`, `RecentDirectories`), an entry's `{type_id, source, format}` resolved by `DocumentFileFlow::readerForOpen()`, the shell's Backstage "Recent" page, and the one start-path rule every file dialog uses.
- `appfw-status-bar.md` — the status bar as a framework surface: two item zones by lifetime/role (left variable/status readouts beside the message area, right stable/action controls anchored right), the registered `StatusBarItem` model (id, title, role, side, provider, overflow priority presets, placement and lookup, separate producer/user visibility, right-click visibility menu, width-aware whole-item overflow, provider withdrawal), the borrow/return ownership contract, the progress cluster as a registered left-side item, and the cluster's control-first layout with flat palette styling.
- `appfw-dock-panels.md` — dock panels as places: a pane is created at its side and joins that side's tab group, closing one hides it (identity, content and side survive), `expand()` puts it back into the group, `isOnScreen()` / `dockArea()` / `onScreenChanged` state and announce the pane's visibility, and `DockPanelToggles` is the way back.
- `appfw-app-info.md` — app identity and app info: `AppInfo` / `AppConfig::info`, `Application::appInfo()`, the about panel and dialogs.
- `appfw-icons.md` — the Qt-free `Icon` bridge, the private vector `SvgIconEngine` behind SVG icons and application marks, and the `IconOptions` fitting surface (fractional margin, antialiasing, per-request size/DPR rendering).
- `appfw-app-hosts.md` — host profiles (kind + capabilities), plugin state/order, shared vs product plugin domains, command requirements and availability, product plugin policy, the CLI host leaf, and the product/app-target contract; the shared CLI action/runner infrastructure is `appfw-cli.md`.
- `apps-product-template.md` — the installed product's composition: one `AppConfig` declaration, the standard GUI/console boot in `src/apps/common`, the product library, the content plugin, shell contributions by id/role, capability guards, the three test seams and the F10 conformance checklist; MeshStudio is the reference implementation.
- `gamedemo.md` — the GameDemo product (demo): the pure `gamedemo::Kit` multi-level level/player model (walking, jumping, stairs, round/box colliders), procedural PBR materials and sky, batched/instanced dusk town with a walkable two-storey pavilion, continuous first-person walking driven by `FrameUpdate`, the custom camera manipulator, benchmark switches and the thin view/plugin composition.
- `app-vntest-cli.md` — the `vntest-cli` front end: console target, identity, options, exit codes, command dispatch, REPL, configuration and streams; framework CLI action/grammar/runner/lifecycle lives in `appfw-cli.md`.
- `meshstudio.md` — the Mesh Studio product (mesh-only): its GUI and console front ends, the algorithm library both of them link (`meshstudio::Kit`: `convert` / `simplifyFile` / `generateNormalsFile` / `simplify` / `generateNormals` / `smoothNormals`, `deleteTriangles` / `mergeNodes`, `modelBounds` and the loader/exporter helpers), the plugin's own `MeshDocument` with the one `MeshDocumentPayload` opener, the Edit and View ribbon tabs (document edits; selection, visibility, framing and panel toggles), the shared selection context menu on the viewport and Structure panel, the structure panel (node tree, per-node visibility, size readout, selection mirror and context menu), `Node`/`Triangle` selection and status-bar summary, and the operation commands both front ends run; B-rep formats, source and display belong to BrepStudio (`ADR-2026-12-27-meshstudio-is-mesh-only.md`, `ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`, `ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`).
- `meshstudio-box-selection.md` — box selection in the viewport (implemented): the generic `Picker::pickRegion()` geometry query, the headless `MeshRegionSelection` resolver over visible triangle-bearing placements, application through the existing `SelectionMode`/`MeshSelection`/`applySelectionChange()` path (replace/add/toggle/remove), the persistent `SelectionTool` (`Click`/`Box`) read by `MeshPickTool` with Alt+left orbit, the non-picking HUD rectangle overlay, the command-bound tool entries (`click_select`/`box_select`, View tab `Select` group buttons, `B` shortcut and the status-bar `Selection tool` menu), and the extension seams for future point-cloud and batch selection.
- `meshstudio-editing.md` — the product's element editing: the address `(entry index, triangle ordinal)`, multi-node and triangle selection as view state (ordered sets with an extended-selection structure mirror) with an overlay highlight that shares the mesh's vertex channels, triangle deletion as an index rewrite that shares those channels, node merging as a flatten of the selected subtrees to one node with one entry per material, and the two lower-layer additions it landed (a leaf-to-entry row in `SceneBuild`, channel adoption on `Mesh`).
- `meshstudio-workbench.md` — the product's workbench framework: the working-copy edit request with revision-checked commit (`beginEdit` / `commitEdit`), the document-owned bounded undo/redo history with a saved baseline and copy-on-write smooth normals, the close/quit question wiring through `ProductSession`, the product Edit tab (Document / Modify / Refine / Cleanup) and the single view-state View tab (Select: click and box selection tools; Selection: select all, invert selection, clear selection; Visibility: hide selected, hide unselected, show all; Navigate: frame selection; Panels toggles), the shared selection context menu on the viewport and Structure panel through generic `Menu` and product `MeshSelectionMenu`, hidden-selection pruning and visibility mirroring, `Shift+H` isolation and `B` box-tool toggling, the selection commands over the visible active-domain population (`Ctrl+A` selects all), live command availability (`Command::availability` overrides plus `MeshAvailabilityRefresh` notifying bound items), the multi-node selection set and headless `MeshVisibility`/`MeshFraming` modules, the shared panel style (`MeshPanelStyle`), `export --scope visible`, the operations built on the protocol (`weldVertices`, `compactVertices`, `flipNormals`, `renameNode`), the algorithm parameter declarations with kit-owned defaults (simplify ratio/boundary, normals shading/crease angle/weighting, weld tolerance/UV and colour seam modes), and the scrollable Properties panel over a headless property snapshot with an inline undoable node rename.
- `meshstudio-reload.md` — the product's reload from the source (implemented): the source record the framework records on format open and `Document` stores, one reading rule shared with the `mesh` type's registered formats (a `MeshFileReadResult` that carries its failure reason), a failed read leaving the document untouched, `adoptSourceModel()` as the one clean install (one broadcast), the entry on the Edit tab's `Document` group, and why the document keeps no pristine copy of the loaded model (the file is the original).
- `robotstudio.md` — the Robot Studio product (design only): one GUI front end, one content plugin and the headless `robotstudio::Kit`; the two document types (`device` = one `Device` + its own `kinematics::State`, `scene` = one `Workcell` + `State`); the one view both answer through a plugin-private `SceneSource` and the `SceneBuild` walk that keeps robotics out of graphics; what each document saves (a scene's joint values are content, a device's pose is view state); the structure / properties / joint panels; the commands, ribbon tab and Backstage page; and the stated deviation from the template's two-front-end checklist.
- `brepstudio.md` — the BrepStudio product (editing rounds landed): a GUI front end, a console front end (`brepstudio-cli`, explicit standalone `convert` action to a chosen mesh format), one content plugin and a headless `brepstudio::Kit`; one `brep` document owning an editable stable-id `Assembly` definition/occurrence graph plus its paired `TessellatedAssembly` display projection, undo/redo/baseline dirty/source state, `delete_face` and `modify_face` (planar normal offset) edits through `brep` immutable revisions on a worker with progress/cancellation and a main-thread revision-checked commit, element-map selection retargeting by occurrence path + stable ids and one-change install; split face/edge view with owner-context display map, domain/mode-driven occurrence/body/element selection (multi-occurrence sets, Replace/Add/Remove/Toggle, panel range selection, highlight/status summary) and a temporary per-view Edge/TopoDS_Face/Edge+Face status-bar display-mode switcher, structure/information panels with expanded assembly/part/body rows and parts/bodies/faces/edges/triangles counts, shared-subassembly occurrence paths, Edit ribbon and View page panel toggles, reload command, derived mesh export (`export_mesh`, all/visible/selected occurrence/body/face) with Export Backstage page, STEP save, config-backed per-open display tessellation precision with document-pinned projection options, and arbitrary replace-face left to backlog `BS8`.
- `appfw-translation.md` — UI text translation: only appfw and above, source language English, translations Chinese only, the Qt catalogue ships with the module and is embedded (a file may override it), loaded at startup with an English fallback.

**base and the rest**
- `async-design.md` — the `src/base/async` design (three rules that must hold).
- `base-crash.md` — crash reporting: `vn::Crash` assembly / report format / handler symbolisation and the crash window.
- `base-logging.md` — `vn::logging`: the level vocabulary, destinations (`LogSink`) and their per-destination threshold, the derived `Logger` level, the default logger and the `VN_LOG*` macros.
- `base-progress.md` — progress primitives: one [0, 1] scale, the move-only reporting handle and the staged scope, coalesced notification, the destruction-order and restart traps, and what appfw adds on top.
- `base-runtime.md` — dynamic library loading (identity is the file, retention is the owner's choice, `lastError` explains a failure) and the cache: one typed `Cache` seam with explicit `Ok`/`Miss`/`Failure` answers, the in-memory implementation that never serialises, one detached sweeper per stored type, and the persistent seam (`KeyValueStore` + `SerializedCache`) whose file/database/network backends live in their own modules.
- `base-shared-ownership.md` — pointer vocabulary and shared ownership in `Ptr.hpp` (`rptr` / `sptr` / `wptr` / `make_shared`): a factory-owned control block in one allocation, 16-byte `{block, T*}` handles, exact type-erased destruction, self-keep through the caller's `const sptr<T>& self` handle, and the migration off the deleted legacy `RefCounted` family.
- `base-system.md` — the platform query module: one platform family per file behind a private seam, the shared policy (pid guard, query-once-and-cache, zero-core fallback, no trailing separator), the per-platform vocabulary written into the headers (`version` spelling, `exists()` semantics, volume-vs-device, the empty answers), and the traps that cost a defect each.
- `brep-operations.md` — runtime B-rep operations: module ownership (`brep` / `brepio` / `geometry`), tessellation and primitive-to-solid contracts, progress/cancellation through the shared base progress range, and failure representation.
- `brep-display.md` — **current**: B-rep display foundation and product boundary: `models::Model` stays topology-free; a revision-local `brep::TopologyMap` sidecar owns ordered face/edge element records with optional `ElementSpan`s; chunk-entry placements become ordinary `Geometry` leaves; lazy chunk-BVH picking and generic line picking stay in graphics; BrepStudio owns the product display map/selection/highlight over its source addresses, while MeshStudio is mesh-only and no longer carries B-rep display modules or a topology-map document slot (no `Geometry` subclass or backend auto-merge).
- `brep-source.md` — the editable B-rep source model (stable-id definition/occurrence graph, complete boundary-incidence `Topology` with shared `ElementKind`, shared shape-to-topology builder, atomic `AssemblyEdit` transaction and shared source validation, source/edit/projection/cache/writer layers implemented; planar `offsetFace` edit, progress/cancellation and a thread-safe cache landed, arbitrary surface replacement in backlog `BS8`): `models::Model` stays topology-free; `brep::Assembly`/`AssemblyDefinition`/`Occurrence`/`OccurrencePath`/`Part`/`Body` own product structure, shared subassembly/part definitions, stable ids and immutable body revisions; `Topology` orders vertices/edges/faces/shells by `ElementKind` with body-unique `ElementId`s plus edge endpoints, face boundary wires/coedges, shell face uses and indexed reverse adjacency sorted by `ElementId`; `PlacedBody`/`ElementAddress` own occurrence-qualified placed-body and source-element addressing; edits return an all-kind `ElementMap` and fresh full incidence, with one shape-to-topology builder preserving provably unchanged ids; `AssemblyEdit` stages body/part/definition/root changes by stable id and commits one validated snapshot or a refusal while sharing unchanged objects; `tessellateToAssembly()` expands occurrence paths into generic model nodes plus per-body/node `AssemblyTopology`/`TopologyMap` records with shared part entries, reusing per-body projections through a bounded LRU `TessellationCache`; edits such as `deleteFaces` rebuild backend shapes without in-place mutation; XCAF maps STEP product structure without expanding shared subassemblies and the assembly writer serializes the validated source graph back to STEP product structure; merge/flatten is not a source operation.
- `models-subset.md` — generic derived model filtering: `models::ModelSubset` borrows a source `Model` and builds a filtered `Model` by node/subtree, entry and per-entry triangle selection; ancestor closure preserves transforms, empty leaves are pruned, whole entries share source meshes/materials, triangle subsets compact vertices/channels into new `TriangleMesh` values, per-node overrides keep different triangle sets of a shared source entry distinct, and malformed/empty plans refuse; BrepStudio mesh export (`all`/`visible`/`selected` occurrence/body/face) and MeshStudio selected export consume it.
- `crypto.md` — the crypto module: algorithms only, one object one direction, incremental and one-shot are synonyms, backend initialisation in exactly one place (`detail::ensureLibraryInitialized`); today's implementation (digest / HMAC / HKDF / password hashing / AES-GCM·CBC·CTR / RSA / ECC plus DER, PEM and password-protected PKCS#8 key files) and the gaps (certificate parsing).
- `di-design.md` — dependency injection (`di`): one `Container` of `Registration` values keyed by `TypeId`; `impl` is a strict subtype of the service type, a factory result must be kind of it at the single resolve exit, a dependency cycle throws, a preset instance is inherently a singleton, and the container is an unsynchronized registry (non-const `resolve()`), not an `Object` service.
- `geometry-axis-surfaces.md` — axisymmetric analytic surfaces (cylinder / cone / torus): the `Placement` value, the shared "in-plane axis" rule (`Frame.hpp`), rectangularly trimmed surfaces, and where spline surfaces stand.
- `geometry-kinds.md` — the geometry families: `Curve` / `Surface` are evaluation interfaces (`Curve<T>` eleven items, `Surface<T>` fourteen including `isValid()`), surfaces add a classification tag (`ElementarySurface` / `BoundedSurface`); no placeholder types remain in either family.
- `geometry-planar.md` — planar geometry: `geom::planar::Curve<T>` is a second contract with the same meaning as the 3D one (not a generic specialisation, not an inheritance), today with line, circle, ellipse, hyperbola, parabola, arc, Bezier, BSpline and offset; the three non-circular conics share `ConicCurve` (centre + start axis + `CN`) while the circle stays out of that layer; an arc is "a circle by value + an angle interval"; family-level algorithms are nearest point, three-way intersection, nearest distance between two curves, arc length and its inverse, and signed curvature; bounded types each have `bounds()` (`math::Rect2`, the ellipse via its support function, splines as a pole box); the module is header-only templates in the same library (`vn::Geom`) and the same global as the spatial side, and names carry no dimension marker.
- `geometry-parametric.md` — parametric geometry is a modelling type (the five `Primitive` subclasses live together in `Primitive.hpp`); the canonical local space and how far OpenCASCADE's responsibilities are pushed back.
- `geometry-primitives.md` — geometry's spatial value types: ownership, naming and contracts of `Aabb` / `Obb` / `LineCurve` / `Plane`.
- `geometry-module.md` — the geometry module's shape and naming: one library `vn::Geom`, one global, four kinds of location (the two dimension trees / `Continuity` / `geom/detail`), the three-step "what goes where" test, five isolation gates (including that `detail` names no dimension and includes no domain), naming rules (no dimension markers on types), and the module-level rejected options.
- `geometry-ray.md` — rays and primitive intersection: `Ray` belongs to `geometry`, intersection hangs off the object being intersected, scene traversal stays in `graphics`.
- `geometry-bvh.md` — the spatial bounding-volume hierarchy: `Bvh` is pure structure (bounds, 32-byte flat nodes, `parent + 1` layout, two allocation-free traversals, `refit`, `validate`), `BvhBuilder` is pure construction (two quality levels, injectable foreign algorithms), and the only thing between them is `detail::BuildJob`; `Obb` volume was measured and rejected (about 2× leaf surface area, containment needs a tolerance).
- `geometry-intersection.md` — intersection pairing and result shape: the verb, the result type decided by the intersection's dimension, out-parameter semantics when `false`, the entry-point pairing table and the gaps; signed-distance root finding for curve × analytic surface (`intersectCurveWithSurface` + `signedValue`) and projection root finding for curve × arbitrary surface (`intersectCurveWithSurfaceByProjection`).
- `geometry-surface-queries.md` — family-level surface queries: nearest point / distance from a point (Gauss-Newton) and ray × surface (three-variable Newton), parameter-window rules, coincidence classification and the cost of local solutions.
- `geometry-curve-queries.md` — a curve's nearest point / distance (root finding on the squared-distance stationary points), nearest distance between two curves, arc length and its inverse, curvature (unsigned in 3D), window rules and the limits of local minima.
- `geometry-curve-discretization.md` — curve polyline approximation: the `CurveSampler<T>` base plus three subclasses (equal parameter, equal arc length, chord deviation), the result-object shell (`curve(c)` / `range()` / parameterless `compute()` / `polyline()`) and its reset rules, `CurvePolyline<T>{points, parameters}`, the 2D/3D shared `detail` kernel, seeding and point budgets, why a corner needs no discontinuity table, and progress hooks left as placeholders.
- `geometry-solid.md` — the analytic-solid family `Solid<T>` (five kinds, by value): nearest point and ray intersection; the model stores dimensions only and builds the solid on demand.
- `geometry-tessellation.md` — tessellating analytic solids: free-function overloads from the five kinds to `Triangulation<T>` (positions / normals / indices), quality parameters, exact normals and vertex duplication, closed and outward winding, and the model-side `meshFromTriangulation()` assembly.
- `imaging-design.md` — the imaging module (CPU pixel data).
- `imageio-design.md` — imageio's public face (container capability table, `Result`/`IoError`, stateless free functions).
- `iobase-vfs-design.md` — IOBase (`vn::io`) VFS and Stream.
- `math-base-layer.md` — `math` is the base layer and holds mathematical vocabulary only: value types / constants / concepts / 3×3 eigendecomposition, 18 headers with no subdirectories and no procedures; root finding, integration, Bernstein evaluation and the spline representation conventions live in `geom` (the two split criteria plus the cost and the reversal path).
- `meshio-brepio-design.md` — meshio / brepio's public face (draft: format enums, `Result`/`IoError`, no singletons).
- `robotics-io-design.md` — Robotics IO (XML, VFS packaging, material libraries).
- `robotics-kinematics-design.md` — Robotics kinematics: the frame tree and state, the axis/origin joint contract, the serial-chain model, the MDH conversion and the analytic Pieper / iterative Jacobian IK solvers.
- `robotics-proximity-design.md` — Robotics proximity (interfaces, the VMR comparison, the FCL integration point).
- `windowing-design.md` — the windowing module's platform-neutral event vocabulary (`KeyCode` / `MouseButton` / the event values) and the window contract (`Window`, `WindowOptions`, `WindowCreateResult`, `NativeWindowHandle`, `createWindow()`): one platform file per OS compiled into the module (X11 and Win32 create, Cocoa refuses with a sentence; no plugin, no registry), the handle carrying its native API, and the runtime source of a resize. The module is named for the concern (2.8); the read-only `WindowContext` was removed for want of a consumer; the one window the framework creates is a `Probe` device's, and presenting through it is built (2.6, `T8`).

## decisions/ — decision records (ADRs)

One ADR records one decision: background, options, decision, consequences, evidence. Status is
`accepted` (or partly superseded, when a live half remains); the date is immutable; when a later ADR
replaces one whole, the replaced file is deleted and its successor states what it replaced - git
keeps the old argument.

- `ADR-2026-12-31-presentation-declarations-answer-by-outcome.md` — **Presentation declarations answer by outcome**: `RenderArea::present(view/pass)` returns `PresentationOutcome` (`Declared` / `AlreadyPresented` / `Refused` + `Refusal`), distinguishing the idempotent same picture from a refusal and naming each cause; a view whose chain names no window pass is refused/reported (`engine.present.no_window_pass`) instead of succeeding with nothing to present.
- `ADR-2026-12-31-tool-activation-is-a-void-command.md` — **Tool activation is a void command with a context contract**: `InputRouter::activateTool` / `SceneView::activateTool` return `void`; a null tool deactivates, a non-null tool with a null context throws `std::invalid_argument` while leaving any earlier activation alone, and the already-active pair is a no-op.
- `ADR-2026-12-31-bvh-adoption-is-a-checked-cache-write.md` — **BVH adoption is a checked cache write; building a cache is a data attempt**: `Mesh::setBvh()` and `Geometry::adoptBvh()` return `void` and throw on an invalid mesh, null/unbuilt tree, wrong stream or count mismatch (leaving the previous cache), while `buildBvh()` / `restoreBvh()` / `prepareBvh()` keep `bool` for data-dependent "no tree cached" outcomes.
- `ADR-2026-12-31-chain-commit-and-background-switch-answer-by-outcome.md` — **Chain layout commits take the one commit path, and the background switch answers by outcome**: `PassChain::commitShape()` is removed and `resize()` routes through `commit()` (one place for name and engine preconditions, converted back to `PlanResult`); `BuiltinPipeline::setBackgroundMap()` returns `ChainOutcome` (`NotStated` for no recipe background, `Invalid` / `Refused` carried through).
- `ADR-2026-12-31-typed-content-release-has-no-outcome.md` — **Content release is a typed void verb with no outcome**: `RenderDevice` / `RenderEngine` replace `releaseContent(rptr<const Object>) -> bool` with typed `Geometry` / `ShaderProgram` / `Texture` reference overloads (and the two existing `Buffer` references) returning `void`; null/non-content become compile-time impossible, uninitialized device and no-device are no-ops, and the backend's `obj_cast` dispatch and stale park-refusal clause are deleted. Backend ABI moves to 47u (vtable slot change).
- `ADR-2026-12-31-scene-box-reads-live-rows.md` — **The scene box reads live rows and the node layer cache is deleted**: `Scene::boundingBox()` unions the selected leaves of `SceneRows::liveRows()` (`layers_union` pruning, conservative `world_box` for view-dependent placements) instead of walking the node graph; `Node::subtreeLayerUnion()`, its witness, the per-node layer cache fields and `LayerEpoch.hpp` are removed because rows are the one layer fold and `announceContentChange()` is the announcement. Backend ABI moves to 46u (with the shared stream identity layout).
- `ADR-2026-12-31-stream-identity-is-one-value.md` — **One stream identity value for per-object and scene caches**: `Geometry.hpp`'s `detail::ChannelStreamIdentity` / `IndexStreamIdentity` / `DrawStreamIdentity` and their one validity/composition helpers replace `Geometry`'s private key field lists and `DerivedStreamCache`'s duplicate `LocalBoundsKey` / `StreamTreeKey`/`make*Key` builders; both caches compare raw buffer/revision/slice/stride/topology values, and only the scene cache's hash functors stay local. ABI moves to 46u.
- `ADR-2026-12-31-models-shape-setters-announce-their-revision.md` — **Models shape setters announce their own revision**: `Box` / `Cone` / `Cylinder` / `Sphere` / `Ellipsoid`, `Mesh`, `PointCloud` and `MixedMesh` face offsets bump `revision()` once when their value changes and leave no-op/equal assignments alone; cache writes and `setName()` never move it; `Mesh::set*Buffer()` validates shared buffers with `std::invalid_argument` instead of a `bool`; `BrepShape` stays the explicit producer-reported exception.
- `ADR-2026-12-31-value-equality-and-host-boundary-validation.md` — **Value equality is defaulted and host-boundary edits throw**: `BufferSlice` / `AttributeChannel` / `GeometryChannel` / `Primitive` / `ShaderStage` compare through defaulted equality (deleting `Geometry.cpp`'s hand-written field lists); `Geometry::addBuffer()` rejects components above `AttributeChannel::kMaxComponents` (4); `ShaderProgram::setStage()` returns `void` + throws `std::out_of_range` and stage edits bump only on real changes; `NodeCacheStats` / `Node::cacheStats()` become `Node::layerUnionRecomputeCount()`; `Primitive::instance_count` is the authored limit clamped at read time. Backend ABI moves to 45u.
- `ADR-2026-12-31-graphics-live-rows-and-explicit-edit-contracts.md` — **Scene queries read live rows; edit contracts throw instead of guessing**: scene ray/line/region queries walk the scene publisher's live baked rows (refreshed from watched buffer revisions), the per-node container bounds cache and `Node::invalidateBounds()` are deleted, and `Buffer::edit()` reaches picking without a re-announcement setter. `Geometry`/`Primitive` invalid edits throw `std::out_of_range` / `std::invalid_argument` (the ignored-edit counter and mixed bool returns are gone), `setRevision()` on `Geometry`/`Buffer`/`Shape` refuses lowering, and all stream caches key exact stream identity. Backend ABI moves to 44u.
- `ADR-2026-12-31-geometry-shape-setters-announce-their-revision.md` — **Geometry shape setters announce their own revision**: the shape setters that change what `description()` builds bump `revision()` themselves once per accepted change (no-op calls do not), while geometry-level `setMaterial()` / `setProgram()` defaults and Node properties move only `contentEpoch()` and bytes stay on `Buffer::revision()`; `setRevision()` / `bumpRevision()` remain the explicit out-of-band report. A public `IRevision` interface and a unified `EditScope` are rejected (`G1` / `G4` / `G8` / `G10`); `Buffer::Edit` stays the raw-write scope and `Scene::Edit` the publication batch. `DerivedStreamCache` keys exact stream identity only (its old geometry-revision field stopped cloned placements sharing); `models::Shape` was later brought onto the same rule by `ADR-2026-12-31-models-shape-setters-announce-their-revision.md`.
- `ADR-2026-12-31-graphics-identity-and-outcome-unification.md` — **graphics pass scopes are minted identities and fallible verbs answer named outcomes**: `PassScope` replaces the `const void*` owner, scoped forms refuse an invalid scope, engine and narrow handles share one verb vocabulary (`passByRole` distinguishes the chain's role lookup), outcome structs are explicit (no default success), lifecycle/view resize verbs return their answers, `RenderPass` is a read-only view with engine writes and standalone execution kept internal, and the no-op material `releaseContent` overloads leave the ABI (revision 43); `Geometry` revision and a kind-variant `PassDesc` are recorded as deferred/rejected trade-offs.
- `ADR-2026-12-27-view-cube-is-navigation-chrome.md` — **the ViewCube is navigation chrome over a view input region**: input participation (`ViewInputRegion`) is split from view attachment and navigation commands (`ViewNavigationChrome : ViewInputRegion`, `ViewNavigation::orientTo`); `SceneView` owns navigation-chrome attachment and offers only the region half to `InputRouter` as a transient per-event candidate. The router keeps no registration, context or navigation dependency, unifies tool/region gestures, and lets the region own hover/presses inside its area before the active tool, replaying a dragged click to navigation; `CameraManipulator::orientTo(ViewOrientation)` is the sole viewpoint writer (orbit centre/distance/projection preserved, pole azimuth from up, invalid refused). The composer owns one cube across chain rebuilds and `BuiltinPipeline` only registers the supplied overlay. Rejects a `Tool` cube, a persistent router slot, one `ViewChrome` mixing input with navigation, host Qt overlay/event filter, direct camera writes, a general HUD-input layer and angle accumulation.
- `ADR-2026-12-27-shutdown-drain-pumps-main-thread-calls.md` — **shutdown drain pumps posted application-thread calls and closes command admission**: `CommandManager::cancelAllAndWait()` waits through `MainThreadDispatcher::runToCompletion()` so a cancelled chain parked on `resumeOnMainThread()` can unwind after the loop stopped, while refusing new top-level commands for the duration of the drain so a pumped callback cannot start work the cancelled snapshot missed; rejects inline worker continuations, an unbounded post-loop event loop, a full `processEvents()` nested loop and a per-command patch.
- `ADR-2026-12-27-step-parse-cancels-through-its-stream.md` — **STEP parse cancels through its stream**: `CountingStreamBuf` is installed unconditionally for `load()` / `loadAssembly()`, checks the progress range cancellation on reads (at most 64 KiB between checks) and ends the stream so OCCT stops scanning; the cancelled parse answers `Cancelled` and caches nothing, with OCCT's truncated-stream diagnostic recorded as accepted residual cost. Rejects leaving the parse uncancellable, abandoning a worker/process and muting OCCT's global messenger.
- `ADR-2026-12-27-status-bar-items-are-registered-placement-nodes.md` — **status bar items are registered placement nodes**: `StatusBarItem` carries explicit id/role/side/provider/content, `StatusBarPlacement` resolves append/before/after by id or role within one side (one-directional anchors, fallback/refusal statuses), the bar queries/visibilities/withdraws by provider, and the progress cluster registers as an ordinary left-side item; user customisation/overflow/command-backed tools stay trigger-gated backlog.
- `ADR-2026-12-27-status-bar-user-visibility-and-overflow.md` — **status bar visibility is owner/user/room and overflow keeps whole items**: `StatusBarItem` gains a menu `title` and `overflowPriority`, `StatusBar` separates programmatic availability from the user visibility toggled by the right-click menu and hides whole items by overflow priority when width runs out (restoring by logical order), and content owns width/elision instead of a generic item max width (`isItemVisible()` answers effective visibility; ABI 56u).
- `ADR-2026-12-27-selection-domain-is-a-view-ability.md` — **a selection domain is a view ability, and one shell status presenter mirrors it**: `gui::SelectionDomains` exposes one ordered option table per view (stable ids, translated labels, active id, set, change event), `CentralDocumentHost::currentViewChanged` announces the synced current view, and one `app_shell` presenter follows it across document open/switch/close without owning selection state (right-side mode action item + left-side summary readout item); no framework domain enum/service or persisted preference.
- `ADR-2026-12-27-status-bar-actions-and-readouts-are-separate-items.md` — **status-bar actions live on the right and readouts on the left**: the two zones divide by lifetime/role; stable action controls use `kOverflowPriorityAction` and stay anchored right while variable readouts use `kOverflowPriorityReadout`, yield first under width pressure and yield to transient messages; selection mode and summary split into separate items owned by one presenter. Rejects a composite cluster item and a third middle zone.
- `ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md` — **MeshStudio operation results are two-valued and cancellation is atomic**: `OperationResult` drops the hollow `implemented` field (`ok`, `changed`, `message` only); `generateNormals` stages computed normals, reports no change when the channel already matches, and leaves the model untouched on cancellation; `simplify` clamps its resolution candidates to the legal grid cap; `NormalsOptions` becomes `GenerateNormalsOptions`; `MESHSTUDIO_KIT_ABI_VERSION` moves to 6u.
- `ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md` — **the MeshStudio document is a `mesh` with one payload and node vocabulary**: the document type id is `mesh`; the product types carry the `Mesh*` subject prefix (`MeshDocument`, `MeshScene`, `MeshSelection`, `MeshHighlight`, `MeshPickTool`, `MeshRenderView`, `MeshInfoPanel`, `MeshStructurePanel`, `MeshRead`, `MeshDocumentOpeners`, `MeshCommandSupport`); `SelectionDomain::Node`/`meshCount()`/Node panel labels replace the overloaded "part" alias; `MeshDocumentPayload` and one opener replace `MeshPayload`/`MeshFilePayload`/`LoadedModelPayload`; `open_test_model` and its fixture move out of the shipped plugin.
- `ADR-2026-12-27-single-shape-tessellation-has-no-paired-model.md` — **single-shape tessellation has no paired model value**: `brep::TessellatedModel` and both `brep::tessellateToModel()` overloads are removed after their only product consumer (MeshStudio) became mesh-only; `tessellateToAssembly()`/`TessellatedAssembly` is the one structured projection, `tessellateToMesh()` stays the direct flat mesh conversion and `TopologyMap` stays the per-body display sidecar; tests move to a one-body assembly projection.
- `ADR-2026-12-27-meshstudio-is-mesh-only.md` — **MeshStudio is mesh-only; B-rep belongs to BrepStudio**: MeshStudio's STEP/IGES/BREP read path, STEP precision settings, topology-map payload/document slot, B-rep display/selection modules (`ModelDisplay`, `ModelElements`, face/edge domains, edge scene, `Ctrl+A`) and `vn::Brep`/`vn::BrepIO` dependencies are removed; `meshstudio::Kit::loadModel()` returns `Result<sptr<Model>>`, `MeshDocumentPayload` carries only display name + model, `MESHSTUDIO_KIT_ABI_VERSION` moves to 5u; BrepStudio and the `brep`/`brepio` libraries own B-rep formats, source and product display; backlog `BS2` is deleted. (Partially supersedes the MeshStudio paired-slot clauses of `ADR-2026-12-25-brep-topology-is-a-model-sidecar.md`.)
- `ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md` — **standalone CLI actions are declared framework jobs**: `CliProductAction` declares `CommandParameterSet` parameters, `CommandOutput` outputs and a typed `CommandResult` handler; `cliActionTableProblem()` validates the table at process setup; action tokens parse through the shared declared grammar into canonical `CommandArguments`; `appfw::runCliFrontEnd()` owns parse/pre-boot/action/host ordering, console logging, exception boundary and exit codes with a product crash-identity hook; a pre-host action receives a shared-stop-source `CliActionContext` with stop token and `OperationProgress` over a shared signal source; BrepStudio/MeshStudio `convert` become declarations over their kits. (Partly supersedes the product-action contract clauses of `ADR-2026-12-27-standalone-cli-actions-are-not-commands.md`, which keeps the action-vs-command decision.) Its machine-result clause was added by `ADR-2026-12-27-standalone-action-results-have-a-machine-document.md`.
- `ADR-2026-12-27-convert-is-format-conversion-not-processing.md` — **`convert` is format conversion, not a processing chain**: MeshStudio's `convert` keeps only format/encoding; `simplify` and `generate-normals` are separate standalone actions over shared `MeshFileOptions`/`CliMeshFile.hpp`, and the kit ABI moves to 7u.
- `ADR-2026-12-27-cli-has-no-one-shot-exec-action.md` — **the CLI has no one-shot `exec` action**: session commands need the open document/view and run only in the REPL or a GUI host; one-shot argv addresses queries/version and declared product actions, with no command result format flag.
- `ADR-2026-12-27-process-options-follow-the-action.md` — **process options follow the action**: the action is the first token, process options are interleaved with action options after it until `--` (never before it), top-level `--help` alone prints the grammar, scopes stay option/action-kind facts, declared action option values bind first, and process-option long names are reserved from action parameters.
- `ADR-2026-12-27-standalone-action-results-have-a-machine-document.md` — **standalone action results have a machine document selected by `--result-format <name>`**: the process option is scoped to standalone product actions (host actions refuse it; pre-boot answers refuse it), `json` is the built-in document rendered by the shared `JsonCommandOutputSerializer` from declared outputs on stdout for every status with progress muted, and a parse-time declared-action refusal preserves `CliInvocation::result_format` so it also answers one document. Rejects reusing `--format`/`--json` at process level or per-action JSON writers.
- `ADR-2026-12-27-brep-face-offset-is-a-normal-offset-edit.md` — **direct face modification is a normal offset on one planar face**: `brep::offsetFace()` moves one planar face along its outward normal by a finite signed distance, unifies coplanar split faces, and returns the same immutable `EditResult`/`ElementMap`; `brepstudio::Kit::offsetFaceInAssembly()` and `modify_face` use the same atomic revision/projection path; arbitrary `replace_face` is not defined and returns only through backlog `BS8`; OpenCASCADE feature/healing modules stay PRIVATE to `brep`.
- `ADR-2026-12-27-brep-operations-observe-progress-on-a-worker.md` — **B-rep runtime operations observe progress; BrepStudio edits compute on a worker and commit on the main thread**: long `brep` tessellation/edit entries accept a `ProgressRange` that drives progress/cancellation, `TessellationCache` is internally synchronized, `BrepDocument` hands a worker an immutable `EditRequest` and commits the validated result on the application thread with a revision guard, and edit commands are `LongRunning` through the shared appfw worker bridge.
- `ADR-2026-12-27-standalone-cli-actions-are-not-commands.md` — **standalone CLI actions are explicit product jobs, not session commands**: a top-level action is a built-in process action or an explicit `CliProductAction` declared by the product front end and run before the Application/QCoreApplication/plugin/config host; a `CommandManager` command name is never an action and commands run only in the REPL or a GUI host (the one-shot `exec` action was later removed by `ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`). `brepstudio-cli convert` and MeshStudio's `convert`/`simplify`/`generate-normals` are explicit `CliProductAction`s whose declarations and typed handlers orchestrate the product kit directly (`ADR-2026-12-27-convert-is-format-conversion-not-processing.md`); `BrepConvertCommand`/`ConvertCommand` are removed. The action-vs-command decision stands; the raw-token product-action contract clauses are superseded by `ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md`. (Supersedes the convert-as-command clause of `ADR-2026-12-01-meshstudio-cli-and-operations.md`.)
- `ADR-2026-12-26-selection-mechanics-are-framework-mechanics.md` — **selection mechanics (modes, modifier mapping, domain groups/state machine, deterministic sets, generic change delta) live in `appfw`; selection content, typed keys, visibility, highlight and picking stay product/view or `graphics`**: one shared mechanics header adopted by BrepStudio and MeshStudio, no type-erased selection service, selection remains view state, `Remove` is pure, and `PickKind`/`additive` give way to `SelectionDomain`/`SelectionMode`.
- `ADR-2026-12-26-brep-product-structure-is-a-definition-occurrence-dag.md` — **B-rep product structure is a stable-id definition/occurrence DAG, expanded only in derivation**: `Assembly` owns a root `AssemblyId`, shared `AssemblyDefinition`s/`Part`s and occurrences targeting stable `PartId`/`AssemblyId`; `OccurrencePath` names an expanded placement; `BodyId` survives body revisions; tessellation expands occurrence paths into generic model nodes paired with node/body records; view selection/visibility and edit results use stable ids/paths, never dense node indices; XCAF preserves shared subassemblies instead of copying them; kit ABI 2u.
- `ADR-2026-12-26-brep-source-is-a-separate-layer.md` — **B-rep source and assembly structure stay outside the generic model**: `models::Model` remains generic and topology-free; `brep` owns an immutable `Assembly`/`Part`/`Body` editable source with stable element ids and edit results/maps; assembly hierarchy is product structure mirrored into generic model nodes, never `TopoDS_Compound` nesting or one flattened topology table; tessellation derives a generic `Model` plus per-body topology sidecars with shared part entries; XCAF reads STEP product structure; edits produce new revisions and explicit maps; the product document owns source+projection+undo; merge/flatten is a derivative/export or explicit edit only.
- `ADR-2026-12-25-brep-topology-is-a-model-sidecar.md` — **B-rep topology is a `brep::TopologyMap` sidecar owned by one document slot, not a `Geometry` subclass or a `Model` field**: `models::Model` stays generic (`Node` / `Entry` / `Mesh` / `Material`); a large B-rep solid is a solid node over bounded chunk entries; element records cover all face/edge ordinals with optional `ElementSpan`s; chunk-entry placements become ordinary `Geometry` leaves; product owns a headless display-map/selection/pick module (per-placement `All` material switch, `Partial` overlay, active kind); picking uses lazy chunk BVHs and generic line picking; no backend auto-merge.
- `ADR-2026-12-24-a-save-as-announces-its-origin.md` — **a save-as announces its established origin to the manager's listeners**: `DocumentManager::saved_as` fires after a successful `saveAs()` recorded source + format and called `markSaved()`; `RecentDocuments` subscribes to it beside `opened`, so save-as callers drop their `remember()` call; a document closed inside an event dispatch is kept alive until that dispatch ends. Plugin ABI 51u.
- `ADR-2026-12-24-a-recent-entry-reopens-with-its-format.md` — **a recent entry keeps the format it was opened with, and one resolver answers every open request**: `RecentDocument` / `RecentReopen` gain `format` (persisted; old records read back empty and reopen by suffix), `DocumentFileFlow::readerForOpen(documents, source, type_id, format)` is the one ladder shared by `open_document` and the Recent page (named format first, else the file suffix; a named format that no longer resolves does not fall back), and `create_document` reports the manager's `CreationResult.reason`. Plugin ABI 50u.
- `ADR-2026-12-23-file-first-open-and-an-explicit-format.md` — **the file suffix is a file-medium hint; open is file-first and names a format explicitly**: `registerFormat()` refuses a suffix another type already claims (one suffix names one format in the manager), `DocumentManager::formatForExtension(extension)` / `readerForExtension(extension)` and `DocumentFileFlow::openFilters(documents)` / `readerForSource(documents, source)` / `readableSuffixText(documents)` add the app-wide scope, `open_document` makes `type` optional and adds the named-only `format` (a named format skips the suffix and hands any scheme to `read` - the door for an in-memory/non-file source and a suffix-less format), `FilePages`'s Open page is one file-first entry plus the shell's `OpenDocumentForm` file picker, and `UserIO::filterGroupText()` becomes public. Source-compatible (plugin ABI stays 49u); rejects choosing the type before the file, a global format without a type, a guessed format, per-type suffix uniqueness searched across types, and first-registration-wins.
- `ADR-2026-12-22-a-document-format-is-a-registered-codec.md` — **a document format is a registered codec of a document type**: `DocumentManager::registerFormat()` registers `{ type_id, name, extensions, read, write }` (`read` = source -> payload the type's opener builds a document from, worker-safe; `write` = the type's content payload (`DocumentTypeRegistration::content`) -> source, application thread); `DocumentFormatInfo` (metadata) and `DocumentFormatReader` (the readable codec) keep listings from holding callables; the readable formats ARE the type's open door (`DocumentTypeInfo.can_open`; `open_entry` is removed) and the framework's one open flow is the shell's `open_document` (`type`, optional `input`; asks with `openFilters()` as `SourceReadOptions.filters`, resolves a `file` source through `readerForSource()` - one appfw `DocumentFileFlow` shared with the Recent page, which lists only a row it resolves - and installs through `openFormatPayload(reader, ...)`); save-as passes the writable formats as named `FileFilter`s (the file dialog's type list; no `askChoiceAsync`) and the picked path's suffix is the one selector; `Document::format()` records the format, `DocumentManager::canSave()` / `openFormat()` / `save()` / `saveAs()` drive the flows, `can_open` / `can_save` / `save_extensions` derive from the formats, `RecentDocuments::reopenFor()` answers `{type_id, source}`; `Document` loses its save virtuals (plugin ABI 47u). `meshio` stays the built-in format library. Rejects a registry in a loader library, a static format list on the type, a format-built Document, keeping the save virtuals, a worker write on the Document, a document-to-content accessor in the SDK, callback-carrying listings, a static extension list on the command, suffix-only save-as, keeping `open_entry` behind a dispatching shell command, an `askChoiceAsync` prompt, and a format prompt for a source with no file suffix. Landed 2026-12-22 (plugin ABI 47u); the file flow moved to appfw (`isFileSource()` beside `fileSource()`) and the install half takes its reader (plugin ABI 48u).
- `ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md` — **the storage medium is apart from the document type**: the document type states format facts (optional `DocumentOpenEntry` receiving canonical source text, `can_save`, file suffix hints), `DocumentSource {scheme, address}` is an opaque reference with one canonical text spelling (`sourceText()` / `sourceFromText()`), and a storage medium is a provider per scheme; `CommandParameterKind::Source` and `UserIO::askSourceAsync()` make a location a declared parameter (base prompt = local file picker), `RecentDocuments::reopenFor()` carries the whole `scheme:address`, `DocumentTypeInfo` keeps only the type's own facts (opener projections move to `DocumentManager::openers()`, `source_scheme` is removed), and the provider registry waits for the first non-file medium (G8). Rejects per-medium type fields, per-type transports, path-typed open doors, a derived `can_save`, a `source` flag on `String`, and `DocumentManager::openSource()` now. Implemented 2026-12-22 in the source-facts refactor (plugin ABI 46u).
- `ADR-2026-12-21-backface-culling-is-a-view-switch.md` — **backface culling is a view switch, stated on the pass and the style**: `PassRenderState` gains `std::optional<CullMode> cullMode` (an override beside `polygonMode`: unset = the content's authored cull mode, set = every command the pass draws) and `ViewStyle` gains `bool cull_backfaces` mapped to the picture's geometry passes' `state.cullMode` in the one style -> `PassDesc` mapping (`PictureStyle` + `PassChain::style()` / `restyle(const PictureStyle&, rows)`, `Viewer::styleChain`), so the switch is one declaration diff and never builds; depth / shadow passes keep the content's cull state and the vk backend needs no change (`vkCmdSetCullMode` is already dynamic state). Rejects a content-only `StateNode(CullMode::Back)` / `setDoubleSided` (a view choice written into the scene; open meshes lose faces), an app-global setting and a `ShadingMode` enumerator. Implemented 2026-12-21 (backlog `T119`): a Fullscreen pass refuses a cull override (`Plan`), so the deferred G-buffer is the cull target behind the full-screen lighting pass.
- `ADR-2026-12-21-normal-matrix-is-packed-per-draw.md` — **the normal matrix of a draw placement is packed per draw**: `VineDrawBlock` grows 80 -> 128 B with `normal` (`transpose(inverse(mat3(view * model)))`, std140 `mat3` at offset 80, `model` / `params` unchanged), packed by `packDrawBlock(model, model_view, opacity, point_size, out)`; `vine_normal.glsl`'s `vnTransformNormal` becomes one `mat3 * vec3` over the block, while an INSTANCED draw composes `transpose(inverse(mat3(vn_InstanceModel)))` in the vertex stage (`(view * model * instance)^-T = (view * model)^-T * instance^-T`). Replaces the 2026-11-28 inverse-transpose ADR (deleted; git keeps it): the inverse-transpose rule stands, the draw factor moves from the vertex stage to the per-draw block. Rejects the push range (128 B host contract full), a reintroduced view block, a per-instance attribute (Vulkan's 16-attribute floor is used up), fragment-stage transform and a scale-shape variant. Implemented 2026-12-21 (backlog `T118`).
- `ADR-2026-12-20-backend-mechanisms-belong-to-the-backend.md` — **the SDK defines the contract; the backend owns its device state**: the frame gate, device clock and frame timeline, retirement queue, target plan, refusal draft and the pipeline-key half of `DrawState` move from `sdk/vine/graphics/` into `gfx_backend_vk/internal` with their unit cases (`tests/test_vk/BackendMechanismTest.cpp`), superseding the placement half of `ADR-2026-11-23` D1; `LoadOp` / `StoreOp` / `AttachmentOps` stay in the SDK (`AttachmentPolicy.hpp`), `tests/BackendSeamTest.cpp` keeps the readback contract values, and `SEAM_HEADERS` / `SEAM_DOCS` become the measured `SEAM_SHARED_HEADERS` contract surface. `VN_RENDER_BACKEND_ABI_VERSION` moves 37u → 38u (no crossing layout or vtable moved).
- `ADR-2026-12-20-a-material-binding-is-a-value.md` — **a material is split into one payload, one published
  value, two content nodes and one binding value**: `MaterialParameters` / `MaterialDescription` / `Material` /
  `MaterialInstance` / `MaterialBinding` replace the polymorphic `MaterialValues` read face and `MaterialItem`
  bit enum; `Material` and `MaterialInstance` no longer derive `vn::Object`, holders store a `MaterialBinding`,
  and `RenderDevice` / `RenderEngine::releaseContent` gain typed material overloads. Rejects a renamed common
  base, one class with an optional parent, Filament-style instance-only attach in the `sptr` model, and
  runtime/macro-generated parameter reflection. `VN_RENDER_BACKEND_ABI_VERSION` moves 36u → 37u.
- `ADR-2026-12-19-what-derives-object.md` — **`vn::Object` is the metatype base, so only a type whose runtime type is queried or that travels as `Object*` derives it**: `Camera`, `Light`, `RenderPass`, `RenderTarget`, `RenderEngine`, `PassChain`, `ImageRef` and `RenderBackend` lose the base and their `VN_OBJECT_META_*` pairs; the `Node` family, `MaterialValues`, `Texture`, `ShaderProgram`, `AxisGizmo`, `FpsOverlay` and `Scene` (reached by `dynamic_cast` from `detail::Backdrop`) keep it. `VN_RENDER_BACKEND_ABI_VERSION` moves 34u → 35u.
- `ADR-2026-12-14-a-command-declaration-has-one-spelling.md` — **a command declaration has one spelling**: `CommandFlags` carried `NeedsDocument` / `NeedsView` beside `CommandRequirements`' `needs_document` / `needs_view`, `effectiveRequirements()` merged two answers that callers could disagree on, and `top_level_only` put an admission rule inside the availability value. `CommandFlags` now states scheduling only (`Undoable` / `Exclusive` / `LongRunning` / `TopLevelOnly`), `CommandRequirements` states the context (`needs_document` / `needs_view` / `document_types` / host capabilities / interactive), and `effectiveRequirements()` is deleted; the retired bits stay unused and `close_document` declares `TopLevelOnly`. Plugin ABI **35u** (flag values and the requirements layout changed), so every plugin is rebuilt; rejects keeping the merge, moving target presence into flags, renaming requirements to admission, and honoring the retired bits as a shim.
- `ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` — **liveness is a lease the value states, not a share the cache holds**: a residency entry's single `intrusive_ptr` did two jobs (validity and liveness), and the counter cannot answer the second - it necessarily contains the cache's own shares, so two devices kept each other's rows alive (`F1`), a release had to BUILD the current revision to name it (`F3`), and finding the holders meant walking the table (`F6`). The four values a table is keyed by (`Buffer`, `GeometryDescription`, `ShaderProgramDescription`, `Texture`) each own one `detail::LeaseCell` and state their end as the first line of the destructor body; entries hold a `Lease` and the scalars they need; the frame end asks each lease, and `releaseContent` runs the same withdrawal body. The death path CALLS NOTHING - one release store, no callback, no lock, no allocation, no queue (the rule `graphics-threading.md` states). Rejects a per-device address count, a verb on `RefCounted` with a control block (`D8`), an observer list (`D15`), an owner-side mixin whose announcement is either late or declaration-order dependent (`D16`), and a weak handle / an id registry (`D3`/`D4`/`D5`). It retires the 2026-11-09 address-key rule and the holding half of the 2026-11-27 withdrawal rule; witness `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue`.
- `ADR-2026-12-10-a-key-is-the-identity-the-value-carries.md` — **a key is the identity the value carries, and a lease says whether it ended**: the liveness ADR took the lifetime duty away from an entry's share; this one takes the remaining duty away from its KEY. Three residency tables answered "which value is this" by address while the content half names every value by `ContentRef{id, revision}`, so every lookup carried a guard ("is this row really my value, or a predecessor at my address?") that existed only because the key was not an identity. The geometry table and the frame's resolution map now key by `GeometryDescription::ref()` (the `NodeId` `Geometry` inherits - nothing minted), the program table by `{ShaderProgramDescription::ref(), variant}`, the image table by `Texture::ref()` (`Texture` mints the one `TextureId` that was missing), and `ResidencyClaims::Key` is the ref itself; the upload table keeps `(address, revision)` because a `Buffer` names no identity. The guard class is DELETED, not documented (`C8` is now the key), the recycled-address cases keep passing because a generation-checked id cannot collide, `~RenderEngine` announces its end as the destructor body's FIRST statement, `scripts/check_lease_announcement.py` keeps that placement for every future `LeaseCell` owner, and `TargetTable::Lease` becomes `Claims` so `Lease` means one thing. Rejects a `GeometryId` (`D1`), a cell-address key (`D2`), a registry-liveness key (`D3`), keeping the guard (`D4`), an automatic announcement (`D5`), unifying `appfw`'s `weak_ptr` lists (`D6`), renaming `vn::Lease` (`D7`), deleting `cachedDescription()` (`D8`) and giving `Buffer` an id (`D9`). `VN_RENDER_BACKEND_ABI_VERSION` moves to `11u`.
- `ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md` — **a file launched with the GUI is opened by the product's own command, after the boot**: `Application::bootFinished()` announces the end of the boot (fired once, after the main window is up and the progress sink closed, before `started()`), `appfw::gui::parseGuiInvocation()` is the GUI front end's one command-line grammar (read from `QCoreApplication::arguments()`, so Qt's consumed options never return as paths), `presentCommandResult()` is the one presentation of a programmatic run's answer, and Mesh Studio dispatches one `open_mesh` per file in order from the notification - so a launch gets the command's worker read, progress bar, cancel, history and failure sentence instead of a second reader. Rejects a synchronous `postLoad` read (no progress, frozen splash), a posted timer or `isBusy()` poll (races the boot gate), `DocumentManager::openSource` (a second open mechanism with no second consumer yet) and a command name in `AppConfig` (grammar in the product manifest). Implemented with `appfw-startup-phases.md` F8, `appfw-app-hosts.md` 2.18 / F11, `appfw-command-manager.md` 2.11 / F12 and `meshstudio.md` 2.19 / F17.
- `ADR-2026-12-09-a-parameter-constraint-is-declared-data.md` — **a command parameter's value domain is declared data, not a callback** (accepted, plugin ABI 32u): `CommandParameter::constraint` carries a closed `CommandTextConstraint` (grapheme length, whole-value pattern) or `CommandNumberInterval`; one checker refuses the first offending value at the funnel, one phrase renders the admitted set into the usage and every refusal, registration refuses a self-contradicting declaration or a default outside it, and the generated form narrows a widget from the same fact. Rejects a predicate field (a process-lifetime closure into plugin code), flat optional fields, a rule grammar, a kind-discriminated parameter and a `CommandValue` bound; a rule that needs the document or the algorithm stays in the command body. Implemented with `appfw-command-constraints.md` and `appfw-command-arguments.md` 2.24.
- `ADR-2026-12-08-hiding-is-for-document-scope-refusals.md` — **hiding is for refusals about which document is open, and the surface says which**: a command item states how a refusal is presented - `CommandRefusalPolicy::Disable` (grey with the reason; the default), `Hide` (off the surface) or `Ignore` (the surface owns its state) - while the framework decides which refusals may be hidden: only those about WHICH document is open (`NeedsDocument`, `WrongDocumentType`), because the user's next New / Open / switch settles them, including staying away while the window is empty; the busy gate, a selection and a missing view keep greying because the moment removes them. A group states it once for its entries and hides itself with its last hidden item, so a title band never outlives its buttons. The judgement stays the command's declaration (`CommandRequirements`), never a document-type table on the surface. Narrows `robotstudio.md` `D17` to its two surviving clauses (no surface-level type table, no tab per document type) and replaces the blanket "hiding is wrong"; a same-day correction widened the list from `WrongDocumentType` alone after the product owner reported the greyed start-up ribbon. Implemented with design pages `appfw-command-binding.md` 2.12 / `appfw-ribbon.md` 2.10 and `robotstudio.md` 2.41.
- `ADR-2026-12-06-robotstudio-is-one-front-end-and-two-documents.md` — **RobotStudio is one GUI front end with two document types, not two applications**: the reference tool's device builder and scene builder become one product because the robotics module already owns both subjects (`Device` with immutable `DeviceData`; `Workcell` owning its objects) and both formats; `device` and `scene` are registered document types (not a mode flag, not a one-object workcell), both answer one plugin-private `SceneSource` to one view, the robotics-to-graphics walk lives in the plugin because graphics and robotics must not learn each other, and the business is the headless `robotstudio::Kit` (no Appfw, no Graphics). A scene's joint values are document content while a device's pose is view state (the device package does not store it). Rejects two executables, a mode flag, an embedded one-object workcell, the walk in graphics/robotics, business in the plugin, a console front end now, and device-definition editing or undo in the first round. Design only.
- `ADR-2026-12-06-close-refuses-and-quit-asks-the-product.md` — **a close is refused, a quit is asked by the product** (accepted; the refusal rule and the teardown are landed): `DocumentManager::close()` asks one gate - installed by the application and composed from `CommandManager::isTargetBusy()` - before `canClose()`, and a refusal changes nothing and carries its reason back to the party that requested the close; a refusal is presented through `UserIO`, never by a framework-chosen dialog. A command never closes its own target inside its frame (the predicate has no notion of "the asker", and the target is borrowed until the frame ends), so the close moves after the frame instead of widening the gate. Quitting is two phases: a request (the last window is about to close) that a product may refuse through a window close gate, and a teardown (`Application::shutdown()`) that never asks - it releases the pending input read, cancels every chain, waits at most `exclusiveDrainTimeout()` and warns when it gives up. The product composes its question (dirty documents + running work) and performs the chosen action *before* answering the gate, so there is no wait/cancel/quit answer enum. Rejects cancel-and-close, a queue, a framework prompt, an `exit()`-level gate and execution-owned documents (`ADR-2026-12-05` `D10`). All of it is landed: plugin ABI 25u marked the batch, and 26u carries `CommandRequirements::top_level_only`, which a command whose close must observe the end of its chain declares; the window gate has no product consumer yet (`../backlog/appfw-close-and-quit.md` `T5`).
- `ADR-2026-12-07-a-document-type-declares-its-creation-parameters.md` — **a document type declares what a new one may be told** (accepted; landed with `create_device` / `create_scene`): the shell's `create_document` was the only new-document entry and a create factory received no values, so a product could not say which kind of device it was making and the scene type could not be created at all. `DocumentTypeRegistration::creation` states the choice in the command-parameter vocabulary, `create(DocumentCreation)` checks the values with the framework's one typed-argument rule and hands the canonical set (defaults filled) to the factory, `create(type_id)` stays the "defaults" form, and `DocumentTypeInfo::creation` exposes the declaration. A menu entry may bind a command together with the values it always states, so "New Positioner" is one click. Rejects one type per kind, kind-as-a-later-edit, a product-side create through `open(payload)`, and a shell that learns a product's vocabulary.

- `ADR-2026-12-08-a-geometry-is-a-shape-and-a-placement.md` — **a geometry is a shape and a placement, and one table
  keyed by the model's type states the kinds** (accepted, kit ABI 5u): `Visual` and `Collision` are the same `Shape` +
  `tf` in two slots, so `GeometrySource` / `GeometryPlacement` / `GeometrySpec` replace `CollisionShape` /
  `CollisionSpec`, and `GeometryTypeInfo` rows are keyed by `vn::Type` descriptors (`Box::desc()`, `Mesh::desc()`) with
  a token, the dimensions or file filters they read, and a factory. `buildShape()` / `readShapeFile()` are the one
  builder and the one mesh reader; `addCollisionBody` / `addVisualBody` and their removals append to the slot the
  command names, and `add_visual` / `remove_visual` join the collision pair as one command set whose `shape` names the
  row. Rejects a second kind enumeration, a runtime role parameter, `std::variant` in the public value, a stored file
  path, two parameter sets (a typed call cannot select a non-default set) and offering BREP before a reader exists.
- `ADR-2026-12-07-a-save-as-is-the-document-types-and-the-shell-asks.md` — **a save-as belongs to the document type, and the host asks** (accepted; landed with the Edit tab's Document group): `Document::source()` and `setSource()` already promised a completed save-as, but no operation existed and `setSource()` is protected, so a created document could never be written and a dirty one could never be made clean. `Document::saveAs(source)` writes and records the new source only on success, `Document::saveExtensions()` states the formats a save of that type writes (empty = nothing to write), and `app_shell`'s `save_document_as` asks through `UserIO` with the document's own list and title. Both products' `save()` become `saveAs(source())`, so each document has one write path. Also adopts `fileSource()`/`fileSourcePath()` as the one spelling of the `file` scheme, replacing two hand-written pairs that disagreed on non-ASCII names on Windows. Rejects a per-type save command, a static `path` parameter carrying one product's suffix, one `save_document` that sometimes asks, and `save()` returning a sentence.
- `ADR-2026-12-06-a-nested-child-is-a-task-or-a-stage.md` - **a nested child is a task or a stage of its caller, and the caller says which** (accepted, plugin ABI 23u): `executeChild(name, args)` runs the child as a task (its own host and scale, a row and a badge count, a jump at the boundary); the new `executeChild(name, args, portion)` runs it as a stage - the caller carves `portion` with `next(share)` from its own scope and the child reports inside it through the same `scope()`/`setLabel()` calls, with NO host of its own, so the bar stays one continuous percentage, the registry has nothing to list or promote, and a background chain's stage cannot touch the bar. The child's code is mode-blind (`range()` is "the root of this execution's scale"); a stage borrows the caller's message line and returns it on every outcome; "one child at a time" is enforced by the context; an empty portion means "run unobserved". Rejects one host handed back and forth, an automatic weight, `Snapshot::operationId` now, a global mode switch, a second ambient bar, presenter-side smoothing, a separate `executeStage()` name, and a `ProgressScope&`+share signature.
- `ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` — **one foreground slot, a document-target busy policy, and a background role** (accepted, designed 2026-12-05): the serialization gate has two halves - the boot half (a `StartupProgress`/ambient host) refuses every top-level command, and the command half (`foreground_busy`) refuses only commands that declare a document target (`needs_document` / non-empty `document_types`), so view/file-only commands stay live (`G4`, `G13`). A non-document `LongRunning` admitted while the slot is held runs as a background task (no slot claim, no main bar, never promoted); `Exclusive` remains the only takeover; a refused command is refused, never queued (`G8`). `commandAvailability()` includes the busy fact and `availabilityChanged` fires at slot claim/release, so a bound item and the gate read one answer; a busy refusal becomes `NotApplicable`. The UI is disabled per ITEM, never by walking the window/widget tree (the subscriptions are the collection; the busy fact is process-global, the target per window: a floating palette uses its owning main window's target, a second main window resolves its own - backlog `T9`). The running chain records its document, `CommandManager::isTargetBusy()` answers it, and `Application` wires it as `DocumentManager`'s close gate; quitting drains via `cancelAllAndWait()`. The task list (app_shell `show_tasks`, dock `vine.dock.tasks`) is the second presenter over `ProgressHost`, live hosts only; its `activeSnapshots()` / `Snapshot::title` additions land with it. Rejects a global busy gate/grey-out, a queue, auto-takeover, a command-level foreground/background mark, execution-owned documents and a widget-tree walk.
- `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` — **a mesh operation reports progress and honours cancellation through one `vn::progress::ProgressRange`** (correction 2026-12-06 superseding the original `OperationContext`): the range is passed by value and consumed, the caller carves a portion and the callee opens its own `ProgressScope`, and cancellation rides the same range (`isCancelled()` is the execution's stop source) - so the kit gains the dependency-free `vn::progress` edge that `base-progress.md` 2.7 already intends for a loader/kernel, and four hand-written band helpers collapse into `ProgressScope::next()`. `Operation::apply(Model&, ProgressRange)` is the overridable (a two-argument form forwards an empty range), `MeshLoader` gains the byte-level/cancellation seam (assimp `IOSystem` + `ProgressHandler`, `IoError::Cancelled`), and `MESHSTUDIO_KIT_ABI_VERSION` moves 2→3 (1→2 was the original seam). Rejects progress in the options (`G14`), `ProgressIndicator&`/`ProgressScope&` in a public signature, a second progress vocabulary, and `cancelled` on `OperationResult` (`G4`). Landed 2026-12-06.
- `ADR-2026-12-04-a-window-is-a-platform-half-not-a-plugin.md` — **a window is a platform half of `windowing`, not a registered plugin** (accepted): the contract (`Window`, `WindowOptions`, `WindowCreateResult`, `NativeWindowHandle`) plus one `createWindow()` factory lives in the module, and the implementation is one file per OS in its `src/` (`WindowX11.cpp` / `WindowWin32.cpp` / `WindowCocoa.cpp` as a placeholder), chosen by CMake - no `WindowBackend` registry, no `window_backend_<platform>` plugin, no backend id. A window API is fixed by the target OS, so the registry would offer a choice no machine makes (`G8`); the only plugin loader is `appfw`'s and `base` may not depend on it (`G2`); `base/crash` and `WindowSystem` already add a platform as one file plus one CMake branch. The X11 half resolves `libX11` with `dlopen`, so the module links no platform library, and a registry stays addable in front of the same factory without an API break if two window servers must ever be chosen at run time.
- `ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` — **the view's interaction is a tool protocol, and picking is one mechanism** (accepted): `Tool` (activation, one gesture, exactly one commit or cancel, a `Claim` per press - `None` / `OnPress` / `OnRelease`), `InputRouter` (press arbitration and capture, the manipulator as standing fallback) and `Picker` (the events' own pixel to `RayIntersectionResult`, the presented camera preferred, the caller's layer mask) own the protocol; the business view keeps the selection set, the result and the undo entry; navigation stays a `CameraManipulator` and is not a tool; `UserIO` stays the text channel and a view pick is a separate request with the same shape, not a parameter kind. Rejects a mode enum, a tool registry by name, a tool stack, pluggable pick providers, selection in the framework, and picking through `UserIO`.
- `ADR-2026-12-04-the-product-owns-its-command-vocabulary.md` — **the product owns its command vocabulary and surface**: `AppConfig::commands` (`CommandPolicy`) carries `excluded` (refused by `registerCommand()` before the factory and by `registerAlias()` as a spelling or a target, so the listing, `help`, the console and the alias map agree the product does not have it) and `hidden` (registered and runnable, but no generated item; `gui::buildCommandGroup()` / `gui::addBackstageCommand()` ask `CommandPolicy::isShown()` before creating one, an empty group/tab/navigation page is not added, and a divider survives only between two shown entries). Hiding is a surface decision, never enforcement; there is no `denied` state because "visible but refuses" is the command's own `availability()`, and the user's `commands.disabled` preference stays a separate, reversible fact. A spelling is either a command or an alias, never both; a policy name that matches nothing is reported at the end of the boot (`unmatchedCommandPolicyNames()`). Implemented 2026-12-04 (no plugin ABI change).
- `ADR-2026-12-03-the-view-ability-answers-the-picture-request.md` — **the 3D-picture ability answers the request, not the widget**: `gui::View3D` returns the borrowed `Viewer` (recipe + style, never null) and a `requestFrame()`, so a command reads or restates the picture without naming a `RenderControl` and a headless host can answer the same ability. `RenderControl` keeps its fast-layer forwards for hosts that hold the widget; `Viewer` keeps the request and its verbs. Rejects keeping `renderControl()`, exposing the request verbs on the view (a second spelling), moving the frame request into `Viewer`, and merging the two types. Implemented 2026-12-03 (plugin ABI 20u).
- `ADR-2026-12-03-the-display-is-one-recipe-and-one-style.md` — **a display request is one recipe and one style, split by what each value owns**: a `ViewStyle` field is a fact ONE `PassDesc` carries (`program_override` / `polygon_mode` / `enabled`) and never allocates; everything else is a `PipelineRecipe` field (which passes and targets exist, their shape, and facts stated on every row). The axis is the one every peer draws (Vulkan PSO vs dynamic state, Filament `RenderTarget` vs `View`, Unreal's project settings vs `FEngineShowFlags`, Blender's target vs `View3DShading`), so "a click cannot build" is the corollary rather than the axiom. `ViewerOptions` stays as the construction pair with no live setter; `setStyle` is one declaration diff (it may be refused, so commands carry an outcome), `setRecipe` validates through `PassChain::canExpress` then performs a SCOPED REPLACE in the view's scope. `BuiltinPipeline::effectivePath` and `BuiltinPipelineDesc::mode` are deleted, so `Deferred + Flat` is refused instead of silently built forward. The viewer builds only the picture it holds (a host's pass or chain ends that), and a checked state reads the live chain. Rejects a per-field patch rule, a static path-to-mode table, a `PictureState` aggregate, one enum per combination, keeping a live aggregate setter, and the command layer computing the cost. Implemented 2026-12-03 (batches `B1`-`B8`): one program object per text, a scoped REPLACE (`PlanScope`), the view's scope for a rebuild, the deleted `effectivePath` / `BuiltinPipelineDesc::mode`, `ViewStyle` / `PipelineRecipe` with `setStyle` / `setRecipe`, and the two command families.
- `ADR-2026-12-02-builtin-pipeline-is-a-recipe.md` — **a built-in pipeline is a recipe that fills a general chain**: composition is already public (`applyPlan`), so `PassChain` becomes the full handle a host can fill (public `addPass` / `addOverlay` / `apply` / `setWindowPass` / `setPicturePass` / `addTarget` / `rebindContent` / role-keyed `setPassEnabled(role, on)`; an overlay's content object stays BORROWED), while the built-in recipe moves behind `BuiltinPipeline` (`build` / `effectivePath` / `BuiltinPipelineDesc` / role and target constants / `setBackgroundMap`) and `ChainDesc` is renamed `BuiltinPipelineDesc`. The recipe keeps no runtime state on the handle: the background is a `Backdrop` content object the chain owns, and the mode refusal becomes the generic "a mode needs a `DrawKind::Scene` picture pass". Rejects a rename-only entry, a `BuiltinPipeline` handle, a generic chain without a recipe noun, a base class per path, and a generic `setPassEnabled` for structural passes. Fixes three live "presenting pass is the content pass" assumptions on the way. Its **As built** section records the second review of the landed handle: one `StatedPass` row table with `apply()` as the only commit (`graphics-architecture.md` 2.21), `setPassEnabled` named for the leaf switch the background also uses, `presentingPass()` resolved on read, and a build that answers null rather than a picture it could not express.
- `ADR-2026-12-01-model-viewer-product-is-meshstudio.md` — the product becomes `meshstudio` / Vine Mesh Studio because its scope includes mesh processing, not only viewing; the plugin UUID and shared `AppConfig::name` stay, while old product-scoped plugin registrations and disable preferences are left untouched (pre-release rename). `MeshLab` is not used because it is an established CNR-owned trademark.
- `ADR-2026-12-01-meshstudio-cli-and-operations.md` — **Mesh Studio gains a console front end and one operation surface**: a mesh operation is a `vn::appfw::Command` whose body lives in a header-only operation layer, registered by the product plugin so the GUI and `meshstudio-cli` run the same body. Rejects a `--headless` GUI mode, a separate conversion tool, a new library module with one consumer, and implementing the algorithms in that batch. Its "simplification and normal generation are declared" clause is superseded by the next entry and its convert-as-command clause by `ADR-2026-12-27-standalone-cli-actions-are-not-commands.md`; the rest stands.
- `ADR-2026-12-01-meshstudio-simplification-is-vertex-clustering.md` — **Mesh Studio simplifies by vertex clustering**: a grid over the mesh's box, one vertex per occupied cell, near-`sqrt(target)` resolution search, so the ratio is a target the geometry can reach; the pass is linear, deterministic and cannot add a flipped triangle or a non-manifold edge. A mesh too small to coarsen says `changed == false` instead of being replaced, a source's normals are re-authored on the surviving triangles, and texture coordinates come from the cluster's representative corner (no re-parameterisation). `smoothNormals()` becomes the one smooth-normal implementation (command, reduced result and opener). Rejects quadric-error edge collapse for now (adjacency, per-candidate validity and a tie-break for a closer ratio) and doing nothing.
- `ADR-2026-12-01-meshstudio-business-is-a-product-library.md` — **Mesh Studio's business is a product library, and its commands stay entry points**: the operations and `MeshDocument` move out of the content plugin into `src/apps/meshstudio/core` (`MeshStudioCore`, `VN_HOST_SHIPPED`, installed into `lib/`), because a plugin is a `MODULE` no other image can link and the suite compiles the header twice; a command keeps the declaration/history/ribbon binding and only calls the library. No action layer above `Command` (the registry already is the one table and the two levels differ by what the execution targets), **no third-party argument parser** on the product or framework path (the declaration already drives parsing, prompts, completion and generated usage; `tp::argparse` has no consumer), and `executeChild(target)` is separate, tracked as backlog `M3`. Rejects keeping the header-only shape, a framework module (no second consumer), a facade class, and `tp::argparse` as the grammar. Its clause that `MeshDocument` moves with the operations is superseded by `ADR-2026-12-04-meshstudio-algorithms-are-a-library.md`; the command, no-parser and `M3` decisions stand.
- `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` — **Mesh Studio's next round is a workbench**: a Structure dock over the current document's node tree (the open set stays the tab strip), selection as view state addressed by MODEL indices with the model-node to scene-node map coming from `SceneBuild`, a GUI parameter form built from `CommandParameterSet` instead of a dialog per command, and undo owned by the document as a stack of shallow models (shared meshes, O(#entries)) under the rule that an Undoable command replaces entries rather than mutating a mesh. Batch stays the CLI; no scripting host, no filter graph. Rejects a layer dialog duplicating the tabs, selection flags on `Model`, a per-command dialog, a framework undo stack, and inverse operations per command.
- `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md` — **Mesh Studio edits address the model's own elements and replace entries**: an edit is `(entry index, triangle ordinal)` plus a node index for structure, because the model and the picker already carry those identities; selection is view state (the pick's geometry is mapped to its entry by a new `SceneBuild::leaf_entries` row), the highlight is an overlay sharing the mesh's vertex channels on its own layer with a polygon offset, deletion rebuilds the surviving index stream, and merging flattens the selected subtree into one node with one entry per material identity, compacting each group's vertices. No flags, adjacency or element ids enter the model, and the loader is unchanged; the one `models` addition is a setter that adopts a published vertex channel. Rejects the MeshLab/vcglib flag-and-adjacency mesh as the document, a half-edge representation, per-face material indices, mutating a shared mesh in place, and selection flags on `Model`. Implemented 2026-12-04 (`M8`/`M9` landed).
- `ADR-2026-12-04-meshstudio-reload-reads-the-source.md` — **reload reads the document's source, and the document keeps no pristine model**: `reload_document` installs a model the file opener just read into the SAME document (tab, view and camera survive), through one `adoptSourceModel()` that recounts, clears dirty and triggers `changed` once; a failed read answers `Failed` with the reader's own reason and leaves the document untouched; a document without a source (a memory payload) answers `NotApplicable`. The source is `DocumentSource{u8"file", <path>}`, recorded by the opener (the value `save` will write back through), and recording it does not tighten `canClose()` until `M5` adds save and its prompt. Rejects keeping the loaded model in memory to restore (a second truth that is O(vertices), stale after save and unsound while smooth normals mutate in place), close-and-reopen, a `--force` parameter, an oldest-snapshot restore, and a confirmation prompt before the `M5` close seam exists. Designed 2026-12-04 (`M17`).
- `ADR-2026-12-04-meshstudio-algorithms-are-a-library.md` — **the algorithms are a kit, and the document belongs to the plugin**: `MeshStudioCore` becomes the kit (`src/apps/meshstudio/kit`, namespace `meshstudio::kit`, header `meshstudio/kit/Operations.hpp`; renamed from `vn::MeshStudioKit` when the package took its own namespace), links `vn::Models` and `vn::MeshIO` (plus `vn::Geom` privately) and no `vn::Appfw` or `vn::Graphics`, and `MeshDocument.hpp` moves beside the plugin's sources - so `test_meshstudio` links the algorithms with no document layer and the link line states the boundary. The kit is the product's SDK: headers under `kit/sdk/` install to `<prefix>/include/meshstudio/kit/`, the target exports as `meshstudio::Kit` from the product's ONE package `find_package(MeshStudio)` (named once at `vn_begin_product(meshstudio PACKAGE MeshStudio)`; every library of the product joins it), and `MESHSTUDIO_KIT_ABI_VERSION` states the binary contract. The algorithms stay free functions over `models::Model`; a composable chain is a separate decision. Rejects one library holding both, two libraries, header-only algorithms, the algorithms in the plugin, the kit inside `VineTargets`, and `Pass` / `Filter` / `Ops` / `Alg` / `Processing` / `Core` as the noun.
- `ADR-2026-12-04-a-package-names-its-own-targets.md` — **a package names its own targets**: the owner names the namespace, so a framework module is `vn::Models` / `libvnModels.so` / `include/vine/models/` / `vn::models` and a product library is `meshstudio::Kit` / `libmeshstudioKit.so` / `include/meshstudio/kit/` / `meshstudio::kit`; the namespace is the package name lower-cased, derived once by `vn_begin_product` as `VN_PRODUCT_NAMESPACE`, and it drives the alias, the file prefix, the export macro head and the export namespace - the real target and the file are `<owner><Name>` (the same string), `EXPORT_NAME` keeps `<owner>::<Name>` as the public installed name, and the include root and the C++ root follow the module's `sdk/` directory spelling. Rejects keeping `vn::` for products (two independently versioned packages in one target namespace), the package name verbatim in CMake (`MeshStudio::Kit`), deriving the namespace from the product id instead of the package, and nesting the product one level deeper under `vn::`.
- `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` — **an operation is a configured object over a kit function**: `Operation` (`Operation.hpp`, with `OperationResult`) states a name and a const `apply(Model&)` and owns no model or run state; `SimplifyOperation`, `GenerateNormalsOperation`, `DeleteTrianglesOperation` and `MergeOperation` live one per header and one per translation unit, hold their options (and a COPY of the references the two set-taking ones use), and their `apply()` calls the free function - the free functions remain the algorithms and the non-polymorphic entry. `runOperations(Model&, span<const Operation* const>)` applies in order, stops at the first `ok == false` or `implemented == false`, prefixes the message with the step's name, ORs `changed` and does not broadcast; `convert` composes it. Queries (`modelBounds`), per-`Mesh` helpers (`smoothNormals`) and I/O (`loadModel` / `exportModel` / `convert`) are deliberately not operations. `Operation`'s vtable is append-only; new classes do not bump the ABI. Rejects free functions only, one class per algorithm as the ONLY API, `std::function` steps, and a graph/filter pipeline. `Step` was rejected as the name. Implemented 2026-12-04.
- `ADR-2026-12-01-parameter-collection-is-one-modeless-seam.md` — **parameter collection is one modeless seam**: a GUI item and a console line both collect through `UserIO::readInputAsync()`, the visual collector is non-modal so the 3D view stays clickable, and a view pick is a producer of the existing `Point3d` value routed by `InputRouter`, not a new parameter kind. Rejects a `PickedPoint` kind (the D14 mistake), a command-level setting naming the collection path (host policy in the declaration), and collecting every parameter one at a time in the console line.
- `ADR-2026-11-30-a-plugin-states-the-framework-release-it-needs.md` — **a plugin states the framework release it needs**: `PluginInfo::min_framework_version` carries a SemVer floor beside the plugin's own version; `VN_DECLARE_PLUGIN` validates the literal at compile time and the metadata blob carries it, so both discovery (no map) and the load path refuse a library this host cannot serve, reusing the `Unavailable` row and naming both versions. `VN_APPFW_PLUGIN_ABI_VERSION` becomes 15u and the blob format 2u. Rejects deriving the floor from the built-with `PluginAbi::framework_version` (it forbids an older host that would work), bumping the ABI for every addition, and "rebuild every plugin on every release".
- `ADR-2026-11-30-a-plugins-location-is-decided-by-the-file.md` — **a plugin's location is decided by the file, not by whoever indexes it**: one `PolicySnapshot::locationOf()` answers "where did this library come from" — the application's own roots first, a registration second — and `refusal()`, a scan's `PluginEntry::scope` and `isPluginEnabled(name, library)` all read it, so a registration that indexes a shipped plugin cannot make `load()` refuse what `loadAll()` loads. Rejects "the registration wins", "each caller answers for itself", and refusing such a registration outright; the same snapshot canonicalizes each registration path once instead of once per plugin per registration.
- `ADR-2026-11-30-metadata-is-read-from-the-module-file.md` — **a plugin's metadata is read from the module file, not by running it**: `VN_DECLARE_PLUGIN` also writes a pointer-free metadata blob into the module's read-only data, and discovery reads it (magic scan + CRC, no container parsing) instead of `dlopen`ing, so a plugin whose static initializer assumes another host can be listed, refused or disabled without killing the process — and an ABI mismatch is refused from the bytes. The blob is an index: `vinePluginAbi()`/`vinePluginQuery()` stay the authority, the ABI revision does not move, and a module without a blob is discovered the old way. Rejects a build-time sidecar, a CMake manifest as the source, container-section parsing, and "rely on static-init discipline".
- `ADR-2026-11-30-a-products-plugins-live-in-its-directory.md` — **a product's plugins live in the product's tree**: a product root is one source directory (`src/apps/<id>/`) holding its front ends and its content plugins, and `vn_begin_product(<id>)` states the id there once and hands it down, so a front end passes no `ID` and a product plugin passes no `PRODUCT`; shared plugins keep `src/plugins`. Rejects keeping the layer split with a `PRODUCT` literal, referencing the owner by target (`PRODUCT_OF`), and renaming `src/apps` to `src/products`. Gate `check_product_ids` gains a rule that refuses an in-tree `PRODUCT` naming a product the tree declares.
- `ADR-2026-11-30-the-host-is-a-test-harness.md` — **the installed host is a test harness, and its content plugins belong to it**: the GUI front end is `vntest` and the console one `vntest-cli`, both declaring one product id so one product plugin install serves both (`vn_add_product` gained `NAME` for the executable name); `demo_plugin` and `test_plugin` are the harness' own content, while `app_shell` and `gfx_backend_vk` stay shared because every product loads them. The framework stops naming a product in its CLI fallbacks (the host's `AppInfo::name` answers instead), and the test suites read the product id from the target property `VN_PRODUCT_ID` instead of restating it. Rejects keeping the framework's own name on an application, deleting the harness, and renaming the shared process identity (`AppConfig::name`), which would move every user's data directory.
- `ADR-2026-11-29-command-availability-is-declared.md` — **a command declares its availability, and one evaluator answers the manager, the binding and the CLI**: `CommandRequirements` (target presence, document type, host capability, interactive) is typed data on the command; `Command::availability()` defaults to evaluating it and a command overrides only for dynamic state. This replaces the old "the command alone checks `NotApplicable`" note, and rejects a plugin-level `host_requirements` gate (it would hide `app_shell`'s text commands), a string `when` DSL, context-id sets as the general model and registration-time external metadata; its `view_kinds` element is superseded by the next ADR.
- `ADR-2026-11-29-view-abilities-are-interfaces.md` — **a target's abilities are interfaces it derives, not a taxonomy the framework keeps**: `CommandTarget` carries references only; a command casts the document (`obj_cast<T>`) or the view (`gui::targetView` then `dynamic_cast`) and refuses with `NotApplicable` when the cast fails; `NeedsView` means presence, documents keep `document_types` as identity, the 3D area is `gui::View3D`, and the plugin ABI becomes 14u. Rejects `ViewKind` (a closed taxonomy that duplicated the 3D-area answer and had one test-only producer), and defers a declared capability id set until a command must grey out before dispatch.
- `ADR-2026-11-29-plugin-domain-is-its-root.md` — **a plugin's domain is its discovery root**: shared `<prefix>/plugins/vine` for cross-app plugins, product `<prefix>/plugins/vine/<product_id>` for one app; `PluginDomain` is separate from `PluginScope`, `PluginInfo` names no app, install scope is compared first (built-in > user > all-users) with product over shared only as a tie-breaker, and a lower-precedence copy is `Shadowed`. CMake gains `vn_add_product(... ID <product_id>)` and `vn_add_plugin(... [PRODUCT <product_id>])` (one entry point; the keyword selects the root, the destination and the RUNPATH depth), and `VN_APP_TARGET` is removed.
- `ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md` — **the command UI asks the command itself, before the click**: `CommandManager::commandAvailability()` evaluates the declared requirements and then `Command::availability()` on a throwaway instance, `declaredCommandAvailability()` keeps the cheap half a listing uses, and `availabilityChanged` / `notifyAvailabilityChanged()` carry the refresh when the fact's owner says it moved; `CommandAvailabilityReason` gains `NotApplicable` and `Unavailable`. Rejects keeping the refusal at dispatch only, adding a declared field per condition, polling, and a per-item provider; closes the dynamic-provider deferral of the 2026-11-29 availability ADR.
- `ADR-2026-11-30-a-plugin-preference-has-two-scopes.md` — **one disabled-list preference, two scopes**: `plugins.disabled` (every product) plus `plugins.disabled.<product_id>` (this one), both recording DISABLED names and answered as a union, so a product can narrow what it loads; `setPluginEnabledForProduct()` writes the narrow key for the running product and is refused without a product id, for BuiltIn, and for an enable the wide key overrides; `PluginEntry::detail` names the scope. Rejects one shared preference, a map value, qualified names, and recording enabled names (that direction needs a tri-state store).
- `ADR-2026-11-27-a-graphics-pipeline-states-two-stages.md` — **a graphics pipeline states two stages, and the builder is
  where that is required**: a program is editable to any stage list, so "is this program drawable" is a question asked
  where it is USED - a fragment-only program is a whole full-screen program and no content program at all. `buildPipeline`
  (the one site that hands modules to `vkCreateGraphicsPipelines`) refuses a pair with a hole and answers which failure it
  was, so the draw is reported as `vk.content.program_stage_missing` instead of as a state the driver refused; a compute
  stage is refused rather than dropped silently. Rejected: the review's "fail the program entry" (it would refuse a legal
  full-screen draw for the session) - review 19 `Z16`.
- `ADR-2026-11-27-a-look-is-one-verb-whatever-the-device.md` — **a look is one verb, and a device only converts itself
  into it**: in `FirstPerson` the mouse drag turned the view about the eye while the arrow keys called `orbit()` - the
  turntable's verb - so the keyboard carried the eye round an arc of the orbit radius, and the design page said a third
  thing (the arrows travel). Travel already had its own verbs while the gaze had none, so the nearest angular verb was
  borrowed from the other metaphor. The gaze now has one implementation, `OrbitCameraManipulator::look()`, and each
  device (a drag's pixels, one key step) only converts into it - review 19 `Z8` / `Z10`.
- `ADR-2026-11-27-a-binding-is-keyed-by-identity-and-can-be-withdrawn.md` — **a binding is keyed by the scene's
  identity, and it can be withdrawn**: the publication override had no end (an empty handle meant "draw nothing" while
  the documentation lent it the meaning "clear", so a host that bound once never saw that scene's later publications
  again) and its row was keyed by the scene's ADDRESS while outliving the scene (a new `Scene` at that address inherited
  the destroyed scene's picture). `Scene` now carries a `SceneId` (the `Handle` rule the repo already states), the store
  keys by it, `RenderEngine::unbindSnapshot` is the withdrawal, and `beginFrame` drops a row whose scene answers gone -
  review 19 `Z6`.
- `ADR-2026-11-27-a-held-entry-is-withdrawn-at-the-frames-end.md` — **a held entry is withdrawn at the frame end where its
  share is the last**: an entry keyed by a `Buffer`'s address must not be the one table that names nothing it is keyed by
  (a fresh `Buffer` starts at revision 0, so a recycled address was served the previous object's bytes silently), and,
  because holding makes the cache an owner, the entry ends in two ways: the host's announcement, or the frame end that
  finds no holder left (`sweepUnheldStreams`). The ENDING half stands and is the sweep's rule; the HOLDING half is
  replaced by `ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` (an entry names the value through a lease instead,
  which is what makes "the host let go" observable at all). Rejected there: hold-only (makes the leak larger), a weak
  handle in `base/core`, an id on `Buffer`, a TTL/LRU, and sweeping at table growth - review 19 `Z12`.
- `ADR-2026-11-27-a-pass-says-whether-it-writes-its-target.md` — **a pass says whether it writes its target**: the
  producer half of the frame ("does this pass change the target it draws into") had three answers and two of them were
  wrong - the scheduler's rule said a clear is not a substitute for a draw (so a consumer could run before a camera-less
  pass' clear with NOTHING reported), and the fill checks said a pass with a target fills it (so a pass that announces
  nothing silenced its reader's report). The pass now owns the answer (`RenderPass::writesTarget()`: a draw packet OR an
  attachment policy, the same rule `passHasEffect` asks of the announcement), and the scheduler's edge, the produced
  table and the wiring's filler check all call it - review 19 `Z11`, with the rejected "a camera-less pass announces
  nothing", "keep the three answers", "describe first and order from the value" and "merge onto the filler rule" shapes.
- `ADR-2026-11-27-a-teardown-is-an-interval-entry.md` — **a teardown is an interval entry**: `RenderEngine::shutdown()`
  takes the lease `prepare()` takes and holds it across the whole teardown, so a call from a frame body (a diagnostic
  sink on the frame thread - where the vk backend reports a lost device) or from another host thread mid-build is
  REFUSED with the cause and tears nothing down, while a frame answered on the thread is joined; and `detail::FrameRunner`
  has ONE life fact (`accepting()`), published by `FramePump::threaded()`, so a stop asked from the frame thread makes
  the runner inline before it returns instead of leaving a loop the next frame is handed to and never runs - review 19
  `Z21`, with the rejected "clear the live flag" / "wait in the sink" / "defer the shutdown" shapes.
- `ADR-2026-11-27-a-take-back-is-accepted-never-refused.md` — **a take-back is accepted, never refused**: the one
  shape change whose caller is a destructor (`~PassChain` / `~SceneView` → `removePassesOwnedBy`) cannot retry, so
  inside a frame it is DEFERRED to the next compile head (and applied by `shutdown()` when no frame comes) instead of
  being dropped with a dead owner's rows - keyed by the registration ticket current at the ask, so a recycled owner
  address cannot take a new object's rows (review 19 `Z22`), with the rejected "defer by address", "wait in the
  destructor", "retry from the host" and "capture the passes at the ask" shapes.
- `ADR-2026-11-27-a-door-is-gated-or-locked.md` — **a door into the engine's shared state is gated or locked, never
  neither**: the image tables (`detail::FrameResources`: standing bindings, the frame's publications, its transients)
  take one lock in every verb a host can reach and the frame head takes the host's bindings as a value, while the
  second door onto a pass' declaration (`bindPassContent`) takes the shape gate `applyPlan` takes and answers the
  three-state `ContentBindOutcome` - review 19 `Z1` / `Z2`, with the rejected "lock four methods", "refuse the host
  verbs outside the interval" and "one lock per table" shapes.
- `ADR-2026-11-27-the-last-interval-verb-answers-a-value.md` — **the last interval verb answers a value**:
  `setFrameThreading` was the one entry of the frame-interval family that returned `void`, so its two refusals existed
  only as `engine.threading.refused_from_frame` / `refused_in_flight`, and a host that started a frame thread to decouple
  its UI had to poll `frameThreading()` and correlate a string. It now answers `FrameThreadingOutcome` (`Applied` /
  `RefusedFromFrame` / `RefusedInFlight`), with the episode kept as the report half so every call still gets its value.
  Rejected: a `bool` (folds the two mistakes into one answer) and `EngineNotReadyReason` (carries states a mode change
  cannot produce); the appfw convenience verb keeps forwarding - review 19 `Z3`, `D14` in `graphics-threading.md`.
- `ADR-2026-11-27-a-share-compares-the-input-the-select-reads.md` — **a share test compares the input the select
  reads**: a chunk was shared on identity, links, the node epoch and the FOLD's serial, while the select also reads the
  row's own placement - which the fold's answer cannot carry, because two placements can fold to the same box. A node's
  per-view placement now keeps its identity while its own facts are unchanged (`AutoTransform` caches it behind the one
  `recompose()` every mutator reaches; `Node::viewPlacement` states the contract and `announceContentChange`'s list
  names placements), and `makeSceneSnapshot` compares `RowOwn::Fold` whole beside the serial. Rejected: the bare pointer
  comparison (a fresh object per read would stop every billboard chunk sharing for no change) and moving the placement
  into `ResolvedRow` (an input is not the fold's output) - review 19 `Z5`, `D14` in `graphics-frame-pipeline.md`.
- `ADR-2026-11-27-a-description-is-built-once-behind-one-lock.md` — **a content description is built once per revision,
  behind one lock**: `detail::DescriptionCache` now holds the rule that `Geometry` / `MaterialValues` / `ShaderProgram`
  used to spell three times by hand, only one of them with a lock - `get` measures the revision, compares it and builds
  inside ONE critical section (a material instance's `revision()` resolves, so the key cannot be measured outside),
  and the rejected shapes are the per-class copies, the atomic-revision-only fix and the lock-free pointer swap.
- `ADR-2026-11-27-a-module-test-links-the-modules-objects.md` — **a module's test links the module's objects, not its
  DLL**: `vn_add_library(... OBJECT_TARGET ...)` compiles the module once and makes the shared library a shell around
  the object set, so `test_graphics` links `GraphicsObjects` (a build-tree target, not `vn::`) instead of the library plus
  twelve copied translation
  units - two definitions of one private class in one process is an ODR violation ASan reports at load, and the
  `if(WIN32)` guard and a second export macro are rejected (the first leaves Windows holding the duplicate, the second
  puts `src/` types on the export table).
- `ADR-2026-11-27-an-upload-is-prepared-then-recorded.md` — **an upload is prepared, then recorded**: a command the
  driver already holds cannot be taken back, so `ContentImages`' texture upload is two halves with opposite contracts -
  PREPARE builds the image, its memory, its view and ONE staging buffer holding every layer and mip (it may fail and
  records nothing), RECORD states the two transitions and one copy carrying every region and answers `void`. The `Z15`
  failure (a refused staging destroying an image the frame had already recorded) no longer exists, the stand-in creates
  its view before its copy, and the upload's barriers now carry the tally - which is what makes "a refused upload
  records nothing" a number `Device::recordingNumbers()` answers (the mutation that records first is red). Review 19
  `Z15`, `vk-backend.md` 2.23 / C16 / P21 / T15 / D13.
- `ADR-2026-11-26-host-program-contract-is-the-push-range.md` — **the host-program contract is the push range, stated
  in the SDK**: `VinePushRange` (128 B: the folded projection and `view * model`) declares what a host-authored stage
  receives and which clip convention the projection carries, while the unbound `VineViewBlock` (288 B, uploaded by no
  backend) is deleted. The block that would have carried camera position, inverse view and time has no consumer today;
  the rejected shapes say what adding it would cost.
- `ADR-2026-11-26-linear-light-is-encoded-by-the-target-format.md` — **linear light becomes an encoded pixel at the
  swap-chain write, by the target's format**: the presenting target's sRGB format is the one encode, an offscreen 8-bit
  format is a DATA format (a lit picture that must survive an offscreen hop is RGBA16F), there is no tonemap or
  exposure, and a readback answers the stored bytes rather than what the window shows.
- `ADR-2026-11-26-a-pass-cost-belongs-to-the-frame.md` — **a pass' record cost is a fact of the frame and travels with
  its answer**: the content half and the engine half measure the same frame on their own threads, the number rides the
  frame value and `publishFrameAnswer` hands it to the pump under the answer's lock, and `frameTable()` joins it to the
  rows BY PASS IDENTITY. Publishing it at the next frame's start (the old shape) gave a host half a number after
  `waitForFrame`, dropped the last frame's, and let a `prepare()` erase one - and meant two different things in the two
  threading modes.

- `ADR-2026-11-26-a-frame-is-recorded-from-its-first-compile.md` — **a frame is recorded from its first compile until its
  answer, and the pump owns that phase**: `recording()` is two facts (`compiling`, the content half's guard; `answering`,
  the frame's own answer) instead of "is the runner busy", and a shape change holds the same phase gate across its
  decision and its change. The runner-shaped predicate was blind to every inline frame and to the whole content half, so
  `applyPlan` could be applied into the compile that reads the slot table it edits (`ReportOnce` became atomic in the same
  batch, because two host threads may ask).

- `ADR-2026-11-26-the-frame-report-is-the-frames-answer.md` — **the frame report is the frame's answer, published with
  it**: the vk driver's books are the recording thread's and `closeFrameBooks` publishes them under a lock, so
  `frameReport()` reads a CLOSED frame from any thread - where it used to read the live books the frame body was writing
  (15 TSan reports with the old read). The alternative was a rule every host had to know, which one consumer's source
  comment had already had to state.

- `ADR-2026-11-26-a-window-frame-owns-the-device-gate.md` — **a window frame keeps the device's frame gate exclusive**:
  present cannot move under the queue's external-synchronisation lock without making a v-sync-blocked present stall every
  other driver's submit, and the window half's refusal episodes are device state. The cost (two windows, or a window and
  an off-screen driver, run their frame bodies one at a time) is stated, and the trigger to revisit is a measured
  two-window render loop.
- `ADR-2026-11-26-buffer-bytes-are-caller-managed.md` — **byte content is caller-managed, and `Buffer` holds no
  lock**: the revision pair orders the bytes (rewrite in place + announce is the streaming path), while growing or
  replacing the storage must happen between frames or as a new buffer object. An internal `shared_mutex` with a scoped
  read lease was implemented and rejected: it puts a threading policy in a value type and charges every producer for a
  case no in-tree host creates. The stream-revision re-upload the investigation produced stays.
- `ADR-2026-11-25-readback-answer-is-one-value.md` — **a readback answers with one value, and has one classifier**:
  `readColorImage` / `readDepthImage` return `ColorReadback` / `DepthReadback` (`ReadbackResult<T>`) - the `ReadbackStatus`
  together with the pixels it classifies, empty on every refusal - so a refused read cannot leave a caller's buffer
  readable as this frame's picture. `ReadbackOutcome` and every `bool` + out-parameter overload are deleted rather than
  deprecated, and so is the seam's second classification (`readbackOf` / `ReadbackState` / `ReadbackRefusal` / ...;
  amendment of 2026-11-25, `BC-42`); the short `(target, attachment)` spellings stay as derivations of the same verbs.

- `ADR-2026-11-25-one-input-list-per-pass.md` — **a pass declares its reads once**: `PassDesc::inputs` is one ordered
  `ImageInput` list and each entry names one identity (`byImage` / `byTarget` / `byName` / `byTexture`), so resolution,
  scheduling edges, the wiring checks, the frame table and `Plan::describe` read the same list in the same order. The
  three vectors (and the "objects win, names are ignored" rule) are gone; only a name can be judged by a plan, only an
  object by the compile, and nothing is judged twice.

- `ADR-2026-11-24-residency-borrowing.md` — **a release ends residency, not the objects**: a target's GPU objects have
  one owner (the device's residency) and are lent to a frame for its life; they are destroyed only when no submitted
  work names them (the park's timeline) and no value the device lent still names them (`use_count` probe, re-asked at a
  later frame end), and neither window makes a release wait (`R6`). `RetirementQueue::ReleaseFn` receives the timeline
  so a release act may ask for another window; the pass handle, `FrameHead::Pass::sources` / `shadow_map` and `FrameAdmissions::borrow`
  are the values that keep a record or a content entry alive until the frame ends (both originally named follow-ups are
  closed - see its appended correction).

- `ADR-2026-11-24-completion-belongs-to-the-submission.md` — **the device's completion watermark is its submission
  sequence, not a minimum over frame drivers**: every `vkQueueSubmit2` takes the next number inside the queue's lock and
  reports its proof after the fence; the watermark is the oldest unproven submission minus one. Driver registration is
  identity only, so an idle engine stalls nothing (the frozen-park defect T61).

- `ADR-2026-11-24-per-attachment-load-store.md` — **a pass states load/store per attachment, and the backend resolves
  the one fact the engine cannot know**: `AttachmentLoadStore` (`LoadOp` + `StoreOp`) is the seam's per-attachment
  pair; `ClearPolicy` / `PassDesc` gain `color_ops` / `depth_op` (empty or unset keeps the group spelling, so every
  existing pass is unchanged), `RenderPass::clearPolicy()` announces a policy when ops are stated without a group
  clear, and vk's `PassLoad` is one entry per attachment with `decidePassLoad` falling a stated `Load` back to
  `Clear` on a set that holds no picture. Backend-only arrays (no author) and renaming `ClearPolicy` in the same
  batch are rejected.

- `ADR-2026-11-23-retiring-the-reference-backend.md` — **the seam keeps promises, not a second reader**: the eight
  shared mechanisms stay in the SDK because each implements a sentence a host can observe (one line per mechanism
  in `graphics-architecture.md` 2.9), and membership henceforth changes when a promise appears or stops being true -
  not when a reader does; `TargetPlan` stays on the same rule (`PrepareReport::pipelines` is the number its resize
  decision protects), withdrawing review 8's single exception. The retirement's terms follow: 24 `vsg.*` diagnostic
  codes leave with no aliases (a stated compatibility event), the comparison documents collapse into vk facts and
  three vk facts move into `vk-backend.md` now, the batch order is `T54` → `T11` → `T58` → delete (the floor raise is
  what the retirement buys), and if the reference stays under another owner the placements are identical with four
  obligations added (a conformance entry condition, an ABI/build-identity rule and a registry-identity rule as
  backlog `T64` / `T65`, and the user page's difference table stated as what the contract allows). The shader source
  language is explicitly not decided here.

- `ADR-2026-11-21-state-identity-and-vertex-format.md` — **state is not data, identity carries the format, and a
  backend bakes only what its floor cannot move**: the primitive's `topology` leaves `ResolvedRenderState` for
  `ResolvedCommandState` (so `applyStateDefaults` cannot guess a data fact), `VertexLayoutKey` becomes one slot per
  declared attribute with its COMPONENTS (a locations-only key shared one pipeline across two vertex formats), and
  vk's private key becomes `vn::graphics::PipelineKey` + `RasterState` (the five items a Vulkan 1.2 device must
  bake), with the vsg dynamic-state list unified and `depthBiasEnable` baked so `setPolygonOffset` takes effect.

- `ADR-2026-11-20-draw-packet-and-fullscreen-vocabulary.md` — **a draw packet is not a draw call, and a
  full-screen pass is not a screen**: `DrawCall` → `DrawPacket` (the owned-copy variant was later deleted; packets borrow
  or carry immutable content tables), the `Screen` enumerator → `Fullscreen` in `PassKind` / `DrawPacket::Kind` / `DrawKind` / `FrameHead::Kind` and
  `ScreenPass` → `FullscreenPass`, `FrameOutcome` → `FrameCallOutcome`, the `Capabilities` forwarders and
  `DeviceClock::WindowId` deleted, `FrameStats.hpp` → `FrameReport.hpp`; `draws` realigned to the item count
  with `draw_packets` beside it; five migration notes (`BC-28`…`BC-32`) in `graphics-rendering.md` 2.10 and
  no aliases - it supersedes the `DrawCall` row of the 2026-11-18 vocabulary ADR. The four kind spellings it
  renamed were then unified into one `DrawKind` on 2026-11-22 (the same ADR's amendment).

- `ADR-2026-11-19-cache-interface-and-backends.md` — one typed `Cache` interface with three-state
  answers; `InMemoryCache` implements it without serialising, a persistent backend serialises into a
  `KeyValueStore` behind an injected serializer, and the rejected erased/byte/dual-form shapes are
  recorded.
- `ADR-2026-11-19-iobase-whole-content-bound.md` — a whole-content read (zip entries, `addFile` on a buffering backend,
  `Zip::decompress`) is bounded at 1 GiB and answers `CapacityExceeded`; `openRead`/sinks/staging carry larger content.
- `ADR-2026-11-19-iobase-writes-publish-whole.md` — every write that replaces a file stages into a uniquely named
  sibling and renames it into place; a failed save or `addFile` leaves the previous file whole.
- `ADR-2026-11-19-progress-range-move-only.md` — the progress reporting handle is move-only: a copy that disarmed its source changed a `const` object's state and let assignment drop a pending portion; move assignment now completes the target first, "empty" is one invariant (`parent_scope_ == nullptr`), and a reference-counted handle is rejected because the reporting moment becomes unknowable.
- `ADR-2026-11-18-plugin-command-attribution.md` — **a command is attributed by the call that registers it, not by the stack it happens to run on**: `PluginLoadContext::registerCommand()` sets the owner tag around that one call and restores it, `PluginManager` holds no tag across a lifecycle hook (the synchronous door pumps, so a suspended hook is not a boundary), and passing the owner per registration (an ABI change for every call site) is rejected.
- `ADR-2026-11-18-the-frame-carries-its-context.md` — **the frame carries its context, and one clock measures it**:
  `FrameContext` (frame id, interval, area size, ratio) is composed by `RenderEngine::frameContext()` and handed to
  `FrameUpdate::onFrame(const FrameContext&)`; the clock is read once per frame at the head of `frame()`, so the value
  is a pure read one frame behind; `FpsOverlay` stops reading `steady_clock` (`BC-25`). Landed on an explicit go
  ahead of its trigger, which the ADR records as not hit.
- `ADR-2026-11-18-names-state-what-is-handed-over.md` — **a public name says what the caller is handed**: `DiagnosticsRoute` → `DiagnosticsHandle` (the route is `Diagnostics`; the handle is what the engine lends), the duplicate `MaterialPtr` alias deleted from `Geometry.hpp`, and the one-argument `resolveRenderState` → `applyStateDefaults`; migration notes `BC-22`…`BC-24` in `graphics-architecture.md` 2.14, no deprecated aliases.
- `ADR-2026-11-18-public-vocabulary-unification.md` — **the public vocabulary is unified on what each thing is**: `RenderCommand` → `DrawItem`, `DrawDescription` → `DrawPacket`, `MaterialBase` → `MaterialValues`, `EngineNotReady` → `EngineNotReadyReason`, `createSession` / `releaseSession` → `createFrameDriver` / `releaseFrameDriver`; five migration notes (`BC-17`…`BC-21`) in `graphics-rendering.md` 2.10 and **no deprecated aliases** - an alias would restore the double spelling the batch removes.
- `ADR-2026-11-18-seam-identity-is-a-property-not-a-namespace.md` — **the seam is a property and a checked list, not a namespace**: the third-round audit's `vn::graphics::backend` alias group is rejected (one class would get two names; it would cover the 8 mechanisms while 25 SDK headers are shared, so the name would understate the seam), and the seam's identity becomes a measured property ("both backends reach it") recorded once in `check_include_hygiene.py`'s `SEAM_HEADERS`, with the two pages that state it (the design page 2.9 and the backend guide 5) required to name every mechanism the list holds.
- `ADR-2026-11-16-authoring-view-and-target-vocabulary.md` — **values carry declarations, behaviour belongs to objects**: a `View` value (`CameraSnapshot` + `Viewport` + layer mask, `CollectView` retired), `RenderArea` → `RenderArea` (surface stays with the platform), a pass's target collapsed into the two values `Target` + `Output`, `PassDesc` as the only authoring shape (`RenderPass`'s 35 setters become a read-only live handle), zero callbacks in values (`before_draw` moves to the object's `update()`, `OverlayLayout` returns a `Viewport`), the dead field `tag` deleted, `setRenderTarget` made real (vk pre-builds; CAP-86 added) or retired, the `releasePass` contract narrowed, `Capabilities` = `Features` + `Limits`, diagnostics gain `origin` (CAP-87), the light set no longer allocated per pass; four normative text revisions plus 26 section-comment cleanups. The 18 batches landed on 2026-11-17, each one's numbers in its commit body.
- `ADR-2026-11-16-redesign-seam-and-vocabulary.md` — **the redesign is names and ownership, not capability**: the two backends' seam (`backend/`'s 25 headers reduced to 6 shared mechanisms + the guard, 18 vsg-only headers moved into the plugin), vocabulary (the design noun `Session` retired in favour of `FrameDriver` / `FrameDriverId` / `WindowSession` / `FrameHead`), a frame in three phases (frame-head resolution under one lock / lock-free recording / one submit lock, `prepare` = `Submission::TransferOnly`), one refusal shape (`DiagnosticDraft`), the target table and the engine composition root put back where they belong, the selection rule collapsed into one; `RenderBackend` the aggregate and `RenderDevice`'s five responsibility faces are kept (`G8`: no consumer), with the trigger conditions written into the ADR; the 18 batches landed on 2026-11-17. §2 and batch 3's "the directory is the seam" are superseded by the next entry.
- `ADR-2026-11-16-no-backend-half.md` — **delete the "backend half"**: directory, include guard, the `VineGraphicsBackendSdk` install component and the file-set gate all maintained one boundary from four places, at a cost above the benefit (`G7`); the 8 shared mechanisms are flattened into `sdk/vine/graphics/` and merged into `vn::graphics` (`Keys.hpp` → `DrawState.hpp`, `ReadbackResult` → `ReadbackAnswer`), and `gfx_backend_vsg`'s own types move into `vn::backend_vsg::core` (`G13`). Gates became property-based (the module must not include a render API or a concrete backend; exported symbols are checked by file list).
- `ADR-2026-11-14-sample-count-refused-not-lowered.md` — **a sample count is a count; a request the device cannot build is refused once, not lowered**: `Capabilities::max_samples` is a power-of-two count (`vsg` used to answer the bit mask 15); above the limit or not a power of two is refused (`SamplesUnsupported` / `UnsupportedRequest`, reported once), so `RenderTarget::samples()` is always the number the images are drawn with; lowering, rounding up and adding a bit set to `Capabilities` are rejected.
- `ADR-2026-11-14-prepare-may-submit-transfers.md` — **preparation may submit one transfer-only batch**: `prepareFrame` still submits no frame (no acquire / no present / no `FrameProgress` movement), but it may record and submit **one** command buffer containing copies and layout transitions, waiting on its own fence — so texture uploads land during loading and `R23` is no longer "except textures"; a second entry point, a background thread, and "upload while filling" are rejected.
- `ADR-2026-11-15-vk-keeps-one-frame-in-flight.md` — **vk keeps one frame in flight**: measured, one `renderFrame()` has a median wall clock of 8.63–8.94 ms and 7.95 ms of device time in the same frame ⇒ **the device is ~90%, host work is ~0.9 ms**, so multiple frames in flight could buy at most ~10% while costing the "draw-then-read" contract; multiple slots and "wait only for the previous frame" are rejected, with trigger conditions (device time below half the wall clock, a product shape that needs to overlap the GPU, a second backend wanting the same semantics) written into the ADR. **Also corrects** `design/vk-backend.md` §2.3, which had earlier read "wall clock including the fence wait" as host work.
- `ADR-2026-11-15-device-is-a-pool-sessions-own-frames.md` — **the device is a resource pool, sessions own frames**: two engines share geometry / shader / texture (one upload, one compile) but **not frames** — `RenderDevice` is the pool (memory, residency cache, targets, pipeline cache, locked per resource), `RenderFrameExecutor` is the session (command pool / fence / constant ring / descriptor pool, thread-confined); residency has three states `Absent → Uploading(owner, frame) → Resident`, only `Resident` may be drawn, a contending session builds a temporary copy instead of waiting (no cross-session blocking); a target is claimed per frame and a conflict skips only that pass; a release parks until every session's `completed ≥ epoch`; a global device lock, per-entry reader/writer locks and one device per engine are rejected; done in two steps (frame gate + contract, then the split, ~1350–2100 lines).
- `ADR-2026-11-14-vk-becomes-the-default-target.md` — **`gfx_backend_vk` becomes the production backend and eventually replaces `vsg`**: platforms are Linux/X11 first and Win32 later (one `WindowSystem` per device; adding a platform is an addition); unimplemented capabilities answer `Unsupported` plus one diagnostic instead of degrading silently; the gates that must pass before switching the default (`releaseRenderTarget`, `readDepthBuffer` or a difference table, device-lost diagnostics, ASan/TSan/validation, platform and performance evidence, user documentation) are written into the ADR; switching immediately and long-term coexistence of two backends are rejected.
- `ADR-2026-11-13-content-seam-stays-in-the-plugin.md` — the content-bookkeeping half (facts table / halves / keys, guarded by `check_vsg_content_seam.cmake`) **stays inside the backend plugin** and is not promoted to an SDK library (`G8`: there is no second backend, so packaging must not precede the consumer); when a second backend appears, move or copy it along the seam.
- `ADR-2026-11-13-staging-keeps-the-reusable-block.md` — upload staging **keeps the reusable minimum-size block** (`staging->size <= minimumStagingBufferSize`) and frees only the one-off large blocks above it: a steady-state upload frame allocates nothing on the host, while a 1.2 GB model load is still not retained; supersedes ADR-2026-11-10's "retain nothing".
- `ADR-2026-11-13-one-engine-one-surface.md` — **one engine drives one surface**: rejects graphics-next's F8 (one engine, many surfaces / `Target{SurfaceId}`); multiple windows mean one device serving several engines (one engine / one area / one `Viewer` per window); `FrameResult.present` / `PresentRecord` stay single-valued; trigger conditions (a real-host dual viewport / a second backend) are written into the ADR.
- `ADR-2026-11-12-adopt-graphics-next.md` — **adopt graphics-next as the next frame-pipeline design** (four one-way layers: content → snapshot → derive → execute); the normative document for the target shape is `design/graphics-frame-pipeline.md` (draft), `K1–K11` turn from "reject the proposal" into "acceptance thresholds and fallbacks per step", and backlog `T32` leaves the trigger-gated table; keeping the status quo, keeping only the landed identity/lifetime layer, and a big-bang rewrite are rejected.
- `ADR-2026-11-12-snapshot-takes-over-collection.md` — **the snapshot taking over production collection is split into 5a shadow / 5b-1 flip the source / 5b-2a public entry / 5b-2b delete / 5b-2c close the passes**: 5a runs both paths and diffs item by item while the old path stays the rendering truth; 5b-1 binds Published mode to `SnapshotSource`; 5b-2a publishes the three-state `Scene::publish()` and lets `FrameWorker` hold `SnapshotSource` directly; 5b-2b deletes `ContentMirror` / `DeltaChannel` / `RenderWorld` / `PublishOutcome` and 23 LEGACY cases; 5b-2c only then deletes the `addPass` family and the runtime refusal; doing it in one step, in three steps, and keeping the mirror plus a debug-only dual run are rejected.
- `ADR-2026-11-11-content-identity-is-a-handle.md` — content identity is a **handle** (`Handle` gen24/domain8/index32 + `ContentRef{id,revision}`), not an address: the public `ContentId.hpp`, `Node::id()`, row identity / mirror keys / `RenderCommand::node` / plan rows / the backend geometry table all move to `NodeId`; landed in three stages (public identity → `ContentRef` as the single key → epoch reclamation); it took the identity half away from the address-keyed cache rule that `ADR-2026-12-10-liveness-is-a-lease-the-value-states` retired.
- `ADR-2026-11-10-render-world-mirrors-content.md` — the render world **mirrors** the content world: content stays on the UI thread (the editing API is unchanged), the mirror (world matrices / world boxes / folded state / proxies) lives on the engine thread and is updated by deltas (a payload is mandatory, so a missing one does not compile), with bytes polled through an atomic revision; the surface belongs to the content thread and the swapchain to the engine thread; handing content to the engine thread (the first draft), per-frame extract, a double-buffered world, locking, a thread per frame, per-pass parallel recording and vsg's threading path are rejected.
- `ADR-2026-11-10-gpu-residency-pinned-by-content.md` — GPU residency is pinned by the **content object (identity + revision)** and reclamation only asks "who is alive right now" (the facts table enumerates the pin set); the time window and the capacity cap are deleted: one criterion replaces today's five (the stream time window, texture/block refcounts, the counterfactual scans of halves and descriptor sets); that the GPU memory is no longer automatically yielded is its stated cost. The first step (`ResidencyLedger` vocabulary + the stream/image/material-block rows) has landed.
- `ADR-2026-11-10-curve-sampling-is-an-object.md` — curve discretisation is an object: a base class plus three rule subclasses, setter configuration and a parameterless `compute()`; computing on construction and "three free functions plus a return value" are rejected.
- `ADR-2026-11-10-bvh-seal-and-coarse-picking-tree.md` — a BVH can be sealed (`seal()` drops the build-time primitive boxes, keeping only nodes / node boxes / order), the picking tree uses coarse leaves of 64 and is sealed as soon as it is built, and vsg and the index upload alias the model buffers (a 14M-triangle picking tree: 1.36 GB → 88 MB, plus 1.18 GB saved in the backend); a separate sealed type, deleting `update`/`refit`, and changing the library's default leaf capacity are rejected.
- `ADR-2026-11-09-buffer-edit-scope.md` — `Buffer`'s write entry collapses into one scope (shared mutable bytes have exactly one writer).
- `ADR-2026-11-09-scene-collection-two-halves.md` — scene collection splits into "bake" and "select" halves (the first half has landed; the second is awaiting measurement).
- `ADR-2026-11-09-box-transform-lives-in-geom.md` — the box transform operator returns to `geom` (`Aabb::transformed()`, affine only, a non-affine transform answers an empty box), deleting `graphics::transformBox()` and the copy in `RayIntersection.cpp`; `Obb` is not offered for now (it cannot represent a general affine transform, and has no consumer).
- `ADR-2026-11-09-solid-tessellation-in-geom.md` — tessellation returns to `geom`: `tessellateSolid()` returns the precision template `Triangulation<T>` (positions / normals / indices), and `meshFromTriangulation()` assembles it into a `TriangleMesh` on the model side; returning `TriangleMesh` (a back edge) and `Buffer` (one extra copy) are rejected.
- `ADR-2026-11-09-solid-closed-set-without-variant.md` — delete the `SolidShape` variant and `solidShapeOf()`: the closed set is expressed by five kinds + `visitPrimitive()` + one overload per kind; the `Solid<T>` family interface and the five kind values are unchanged.
- `ADR-2026-11-09-bvh-shape-is-the-tree-storage.md` — the BVH's shape is its own storage (`BvhTopology`: three arrays plus parallel node volumes) and `BvhTopology.hpp` keeps only vocabulary; restore and move get two entry points (`RestoreTopology`, `Bvh::restoreTopology()`) and one check. Inner classes, AoS transcription and accessor-ising are rejected.
- `ADR-2026-11-04-curve-evaluation-interface.md` — the curve family becomes an evaluation interface (`Curve<T>` virtuals + `TrimmedCurve`), and `Ray` leaves the family.
- `ADR-2026-11-04-surface-family-queries.md` — family-level surface queries use free functions + parameter windows + Newton iteration; the `Surface` interface is not extended and no per-type special cases are written.
- `ADR-2026-11-04-surface-evaluation-interface.md` — the surface family becomes an evaluation interface (`Surface<T>` thirteen virtuals + two classification tags), superseding item 6 of the curve ADR.
- `ADR-2026-11-04-geometry-precision-and-instantiation.md` — geometry types keep the precision template, with both `float` and `double` explicitly instantiated and exported.
- `ADR-2026-11-04-geometry-kinds.md` — geometry families are classified with empty tags, not virtual base classes.
- `ADR-2026-11-04-primitive-is-a-shape.md` — parametric geometry is a modelling type (`Primitive` subclasses) and the algorithms belong to the surfaces; OpenCASCADE shrinks to STEP parsing and tessellation.
- `ADR-2026-11-05-primitive-is-a-modelling-base.md` — `Primitive` is a modelling base: it holds no solid, its five subclasses store dimensions and `solid()` builds on demand; the geometry kinds are renamed `*Solid`.
- `ADR-2026-11-05-planar-curve-contract.md` — a planar curve is a second contract (same names and meaning as 3D, no inheritance between them) and the shared vocabulary stays in `math`; a generic `Curve<PointT>`, inheriting the 3D contract, and embedding `z = 0` are rejected.
- `ADR-2026-11-05-planar-trimmed-curve.md` — the generic trimmed view `TrimmedCurve<T>` (`shared_ptr` base curve + interval) replaces `ArcCurve`; the tight box of an arc returns to `CircleCurve::bounds(first, last)`.
- `ADR-2026-11-05-planar-offset-holds-handle.md` — a planar offset holds a `shared_ptr<const Curve<T>>` base curve and its order is the base curve's capability minus one (capped at 2); `isValid()` is false when the base cannot supply a third derivative.
- `ADR-2026-11-05-curve-derivative-capability.md` — derivatives are exposed by capability: `Curve<T>` gains non-pure `maxDerivativeOrder()` / `derivativeAt(u, order)`, answering `std::nullopt` out of range; making one order pure virtual and the OpenCASCADE-style arbitrary order plus exceptions are rejected.
- `ADR-2026-11-06-space-third-derivative-and-offset.md` — the spatial curve family gains a non-virtual `thirdDerivative()` and a capability override (reporting 3), `OffsetCurve` answers the second derivative through the base's third and becomes a constructible value type, with order = base capability minus one.
- `ADR-2026-11-06-merged-geom-module.md` — `geom/planar` and `geom/spatial` merge into `src/base/geom` with a single library `vn::Geom`, and the two SDK trees share one `geom/geom_global.hpp`; 2D/3D isolation moves from a compiler guarantee to `check_geom_layering.py`.
- `ADR-2026-11-06-geom-detail-subtree.md` — the module gains a `geom/detail/` subtree for the dimension-independent shared implementation (curve scalars, window/tolerance rules, bracket narrowing, arc length and its inverse, two-curve refinement); both trees may include it, it may include neither, and public names do not move.
- `ADR-2026-11-06-spline-model-moves-to-geom.md` — the B-spline knot model and basis functions move into `geom/detail` and `Continuity` into the `geom` root, the criterion being "does the signature name a data model of ours"; `math` keeps only mathematical vocabulary and numeric procedures (supersedes the decision that `math` is the base layer; git holds that record).
- `ADR-2026-11-06-math-keeps-only-vocabulary.md` — root finding, integration and Bernstein evaluation also move to `geom/detail` and `math` keeps only vocabulary (supersedes the decision that the numeric kernels live in `math`; git holds that record); the cost (a non-geometry module must depend on `vn::Geom` for an integral) and the reversal path (promote to its own module when a second consumer appears) are written down.
- `ADR-2026-11-06-geom-contracts-nested-under-module.md` — both contracts sink into the `geom/{planar,spatial}` directories and the `vn::geom::{planar,spatial}` sub-namespaces (superseding the previous entry's "keep sibling directories"); re-exports go to zero, directory and namespace agree; and one expected benefit that did not materialise is recorded (nesting cannot shorten `geom::detail::`, because the contracts have their own `detail`).
- `ADR-2026-11-07-crypto-api-shape.md` — the crypto API shape: two factories rather than a `mode` flag, incremental GCM buffering and computing at the end (a failure would release unauthenticated data; the cost and the escape hatch are written down), and backend initialisation in one place inside the module.
- `ADR-2026-11-07-certificates-and-legacy-keys.md` — a certificate yields its public key only and makes no trust decision (the boundary named F15, not a gap), legacy `Proc-Type` PEM is read but never written, and `WOLFSSL_MD5` becomes explicit (an enum with `kMd5` cannot rely on a preset's side effect).
- `ADR-2026-11-07-encrypted-private-keys.md` — password-protected private keys use PKCS#8 + PBES2 (AES-256-CBC + PBKDF2) rather than a home-made container: the whole value of a private-key file is that other tools can read it; a `toPrivatePem(password)` overload (a name must state a format change), a hard-coded iteration count, and writing PBES1 are rejected.
- `ADR-2026-11-07-bvh-as-structure-plus-builder.md` — the BVH splits into structure and builder (`BuildJob` is the only contract); `Obb` volume was measured and rejected; supersedes `geometry-ray.md`'s `D5`.
- `ADR-2026-11-07-mesh-triangle-tree-cache.md` — a mesh carries triangle identity (`triangleCount()` / `triangleAt()` move up to `Mesh`) and treats the triangle tree as a cache (`Bvh<double>`, one primitive per triangle, id = index).
- `ADR-2026-11-07-incremental-api-shape.md` — the incremental API's shape and names: one-shot work uses free functions (`digest()` / `hmac()`), incremental work is named after the thing itself (`Hasher` / `Hmac`), methods are `update()` / `finish()`, and the home-made `*Calculator` names are dropped.
- `ADR-2026-11-07-aesgcm-streaming.md` — AES-GCM becomes truly streaming (buffering removed): wolfSSL 5.9.4's `Init/Update/Final` entry points plus `WARN_UNUSED_RESULT`, at the cost that "decrypted output is untrusted before `finish()`" must be stated explicitly.
- `ADR-2026-11-04-surface-placement-value-type.md` — a surface's frame is the value type `Placement` (origin + main axis + X direction), not an inheritance layer; the "in-plane axis" rule still lives only in `Frame.hpp`.
- `ADR-2026-11-04-isvalid-on-family-interfaces.md` — `isValid()` is a pure virtual on `Curve<T>` / `Surface<T>`, so a `const Curve<T>&` can be asked too; `Plane` therefore gets a zero-normal criterion for the first time.
- `ADR-2026-11-04-bspline-without-knot-breaks.md` — a spline's internal multiplicity never exceeds the degree: internal multiplicity = degree + 1 is the gap, `isValid()` refuses it, and `C0` therefore always means "the pieces meet at a point".
- `ADR-2026-11-03-geometry-primitives-ownership.md` — the spatial value types belong to `geometry` and the axis-aligned box is renamed `Aabb`; `Rect2` stays in `math`, with no compatibility alias.
- `ADR-2026-11-03-brep-operations-module.md` — runtime B-rep operations become their own `brep` module; `geometry` never touches OpenCASCADE, and detection is centralised in `VineOpenCASCADE.cmake`.
- `ADR-2026-10-24-command-target.md` — a command's target is the view (`DocumentView`), layers may be null, requirements are declared per command, and `RenderControl` is not a target.
- `ADR-2026-11-01-translation-scope.md` — only the UI layer (appfw and above) is translatable; the source language was Chinese, the catalogue used Qt Linguist, and v1 had no runtime switching (the source-language item is superseded by the next entry).
- `ADR-2026-11-02-english-source-language.md` — the source language becomes English with Chinese in the catalogue; a missing translation falls back to English and a non-Chinese system lands on `en`.
- `ADR-2026-11-01-translation-catalog-embedding.md` — the translation catalogue ships with the module and is embedded in it, with a same-named `.qm` beside the module able to override it; the language set is Chinese and English only, so there is one Chinese catalogue.
- `ADR-2026-10-28-ribbon-roles-and-placement.md` — Ribbon places by role + id + anchor, and the drop zone is a resolver invariant; no global sequence numbers and no item ids.
- `ADR-2026-10-28-backstage-overlay-window.md` — Backstage uses a top-level Tool window rather than a SARibbon child-control overlay (whose native surface gets occluded).
- `ADR-2026-10-30-crash-handler-x11-on-linux.md` — the Linux crash window is hand-drawn with Xlib + Xft (system libraries, no UI toolkit linked; supersedes the same day's Qt version).
- `ADR-2026-10-28-document-tabs-and-floating.md` — document tabs live in the central area, and a float is its own top-level window (it does not enter the dock tree).
- `ADR-2026-10-28-central-area-shows-current-document.md` — the central area shows the current document only, and a floated current document is represented by a placeholder page (one `current`, three places agreeing).
- `ADR-2026-10-24-command-target-no-window-query.md` — the target takes one path only: no window-level "current 3D area" query, and the view's accessor is `renderControl()` (partially supersedes decision 4 of the previous entry).
- `ADR-2026-10-24-tabs-not-mdi.md` — a window shows one view at a time (tabs); seeing several 3D areas side by side is expressed by the view's own panes, with no MDI or split-screen.
- `ADR-2026-10-24-material-model.md` — material becomes a single metallic-roughness PBR model plus sparse instances; the alpha mode enters the material and the G-buffer is re-laid out.
- `ADR-2026-10-24-light-block-typed-lights.md` — the light block becomes a typed light array (position / range / cone angle), shared as one UBO by both paths.
- `ADR-2026-10-24-shader-parameter-abi.md` — shading parameters are hand-written and deduplicated; no reflection and no material DSL.
- `ADR-2026-10-23-no-multi-parent-dag.md` — no multiple parents: a strict tree plus instancing.
- `ADR-2026-10-23-instancing-per-primitive.md` — instancing hangs off `Primitive` and has no scope.
- `ADR-2026-10-23-l2a-reverted.md` — L2a is reverted; layered targets wait for L2b.
- `ADR-2026-10-22-engine-schedules-passes.md` — pass scheduling lives only in the engine.
- `ADR-2026-10-22-cache-unbounded-explicit-release.md` — caches are not capped; release is explicit.
- `ADR-2026-10-22-msaa-target-property.md` — MSAA is a target property; colour and depth each resolve one image.
- `ADR-2026-10-21-colour-space-in-types.md` — colour space and numeric domain go into the types.
- `ADR-2026-10-19-produced-vs-imported-image-sources.md` — produced and imported image sources are not merged.

## research/ — research and proposals

Non-authoritative and dated; once adopted, the result moves into `design/` or `decisions/` and the file
here is deleted. Every proposal and audit this tree carried has been converted except these records,
which exist because the third-round audit's open items were left with no home when its page was
deleted (git is still the archive for the page itself), because a review's findings and deferred
proposals are a working record for the batch that follows them, and because the fifth, the eighth to eleventh,
the seventeenth and the eighteenth reviews compare against the peer engines at a level a design page cannot carry.

- `appfw-command-capabilities-2026-12-01.md` — proposal for open document/view capability IDs as a listable mirror of target-owned ability interfaces, including the headless CLI boundary and ABI/test implications (T12).

- `graphics-2026-11-18-audit-4.md` — the third-round audit's open items (`B3`-`B14`, `T-04`-`T-16`)
  re-established against the tree, plus the drift the re-check found (`A4-01`-`A4-04`).
- `graphics-2026-11-18-review-5.md` — the fifth pass: the first-contact example that did not compile,
  four section references that led nowhere, the three derivation verbs written down, the eight-engine
  benchmark, and the two deferred proposals (`T40` `FrameContext`, `T41` the `DiagnosticsRoute` name).
- `graphics-2026-11-19-review-6.md` — the sixth pass, on the two dimensions the first five rounds did
  not walk: two P0 correctness defects in the incremental edit path (a chunk that holds only
  descendants of an edited node is served from the previous snapshot; the re-fold seeds its inherited
  value from a container row that never holds one), the oracle gap that keeps them green, six P1s
  (the diagnostics counters, `setDevice`, `FrameResources::releaseAll`, the engine thread's exception
  barrier, the guide's §3.4/§3.5 residue, vsg's material byte figure), and a section-by-section
  re-verification of the threading model (`T31` is closed).
- `graphics-2026-11-20-review-7.md` — the seventh pass, on implementation quality: one byte-identical
  38-line box builder unified (`OverlayMesh.hpp`), one helper per state-priority item, one
  `Geometry::updatePrimitive`, one `retakeDescription`, `Aabbd::isValid()` / `Light::hasDirection()`
  rather than their hand spellings, nine comment corrections, and the verified candidates left alone
  with their reasons (the two ray formulas, zero-consumer public API, the four large splits).
- `graphics-2026-11-23-review-8.md` — the eighth pass, on concepts and capabilities with `vsg` on its way
  out: the five seam mechanisms whose only consumer becomes vk (and the three that are vocabulary), the
  parity suite as vk's only cross-implementation oracle, the 20 public SDK headers that name a backend
  (41 mentions) and the 24 `vsg.*` diagnostic codes as a compatibility event, the capability proofs that
  die with the folder (two live windows on one device; the feature↔report pair whose only case skips
  itself), the floor raise as the capability the retirement buys, and four batches to run before the
  deletion. Also the Linux build break this round found and fixed (the X11 `TestDisplay` lost its default
  constructor), and two stale premises in T10/T60.
- `graphics-2026-11-25-review-9.md` — the ninth pass, on the vk backend's SYSTEM, concepts and framework:
  the twelve mechanisms with their owners and witnesses, the seven places the design is ahead of its
  peers, and nine findings - content streams are the only resource still in host-visible memory (and the
  header says otherwise), the shader-variant rule has no owner in the layer that owns the shaders, device
  choice ranks before it filters, three content kinds have three build-admission spellings, a cold
  glslang + PSO build runs inside the device-wide cache lock, the recording path allocates per draw and
  re-states state per pipeline bind, a pass' read set is resolved during recording instead of at the head,
  the descriptor-set ceiling is combinatorial with no stated trigger, and two sentences that contradict
  their mechanism. The batch that followed (same day) fixed four of the nine in the tree - the two
  contradicting sentences, the read set resolved at the claim and held by the pass slot, the per-command
  bind lists and the state shadow across a bind, and filter-then-rank device choice - and the rest are
  backlog `T17` (amended: the cross-driver cache-lock stall and the build-admission vocabulary), `T67`
  (device-local streams), `T68` (the SDK-owned variant rule) and `T69` (the descriptor ceiling).
- `graphics-2026-11-25-review-10.md` — the tenth pass, on the three artefacts the module's discipline rests
  on rather than on its code: the design corpus, the concept inventory (101 headers, 139 exported types) and
  the extension surface. Seven findings - the extension table (2.11) names propagation sites, so it has
  already drifted and is still the table `DrawKind.hpp` sends a developer to; numbers in normative prose have
  no witness and two are wrong (35 vs 37 seam headers, 186 vs 220 `test_vk` cases); `RenderStateOrigin` is
  computed for every command and read by nothing outside the tests; the closed/open split of the public enums
  is nowhere stated; `RenderDevice`'s 14 defaulted verbs have per-verb reasons but no rule, and
  `releaseRenderTarget`'s default leaks silently; `ImageSource.hpp` is named after the engine's half of a
  concept a host writes as `ImageInput`; and the surface's three header granularities have no stated rule.
  All six steps landed the same day (`L3` deleted the origin table with an ABI bump, `L6` renamed the header);
  the page's tail records where three of them changed shape, and a follow-up batch corrected the one pointer the
  round itself left stale plus the remaining live "both backends" sentence in the corpus (the historical ledger
  rows and the retired-backend page keep their original wording).
  Also the measured layering (`G2`: 0 leaks in five directions, 0 API-family dependencies) and the seven
  things the design does that the peer set does not.
- `graphics-2026-11-25-review-11.md` — the eleventh pass, the first one on three-dimensional SEMANTICS
  rather than engine mechanisms: no single owner for handedness / up axis / world units; normals transformed
  by `mat3(modelView)` instead of the inverse transpose under the documented non-uniform scale; negative
  scale mirrors winding while `frontFace` is fixed; missing normal channels read an undefined attribute under
  the default lit program although the header promises a derivation; degenerate `lookAt` silently falls back
  to the identity view (not a zero matrix, as the first draft said) and frustum parameters are unvalidated while
  the stored up can disagree with the resolved basis; two
  clip-space conventions whose prose says the near/far direction backwards; light units that are not glTF's
  cd/lux and a diffuse lobe without `1/π`; Mask opacity feeding the cutout threshold while sorting opaque;
  a sort-key comment with the depth direction inverted. Includes the peer comparison (three.js, OSG, glTF,
  Vulkan/D3D12, Unity/Unreal/Filament), what does NOT transfer, and a proposed order; adds no backlog entry.
  (The twelfth to sixteenth passes - the frame interval, the frame answer, the vocabulary - are recorded in
  `memory/graphics.md` and carry no research page.)
- `graphics-2026-11-26-review-17.md` — the seventeenth pass, on the three-dimensional surfaces review 11 did not
  reach: picking, transparency, face orientation, the host-program contract, the display pipeline and the geometry
  boundary. Nine findings - the presented-picture pick ray starts an ORTHOGRAPHIC pick in the middle of the depth
  range, so everything nearer (the fitted model included) is behind the ray's origin and unpickable, and its only
  test pins the line, not the origin (this corrects review 11 `V6`, which held for perspective only); opacity below 1
  moves a draw to the transparent queue but never turns blending on, although `BlendState`, the guide and the sort
  all say it does (the demo works around it with a blend `StateNode`); everything is double-sided by default, a back
  face is lit with its away-facing normal, and glTF `doubleSided` is not imported; the pick and the picture read six
  different facts (billboard pose, topology override, lines and points, scene visibility, the pixel corner, clip
  planes); the host-program contract has no owner (the push-range layout is backend-private, the projection is folded
  undocumented, `VineViewBlock` is bound by nobody and `buildViewBlock` does not exist); linear light is quantised to
  8-bit before it is encoded and nothing owns the transform; 32-bit indices, no primitive restart and no per-instance
  attribute are a closed boundary nobody wrote down; a depth-only clear is not "inside the pass' viewport"; the
  opacity setters clamp nothing and zero still draws and picks. Verified that review 11's `V2` / `V3` / `V4` / `V10`
  are still in the tree. Adds no backlog entry.
- `graphics-2026-11-27-review-18.md` — the eighteenth pass: a re-review of reviews 11 and 17 on the tree that landed
  them, and the one three-dimensional surface neither had opened, NAVIGATION (the wheel, the orthographic picture, the
  first-person mode). Twelve findings - `W3`'s back-face normal made a MIRRORED subtree shade from behind with culling
  off, so review 11 `V3`'s recorded limit and trigger no longer describe when it fires; in an orthographic picture the
  wheel moves the eye and changes nothing the picture shows until the eye reaches the scene box, after which each notch
  zooms OUT (the orthographic wheel in three.js is a zoom); the wheel's step is a constant world length although its
  comment and the demo say it is proportional; `setDollyToCursor` has no reader on the wheel path and the wheel path
  has no test; the orthographic scale has no name (it is `distance * tan(fieldOfView / 2)`, a parameter documented
  "perspective only") and the manipulator overwrites the off-centre window the camera keeps whole; Z-up is the
  convention by five defaults and one private constant and is declared nowhere a host reads (`V1` sharpened, and
  review 11's "implies Y-up" was the wrong inference); the shadow pass reads neither the alpha mode nor the opacity, so
  a Mask caster casts its quad; the draw block's `model` is written for every draw and read by no stage; the sky is a
  world-sized box with no depth contract; a first-person look is an orbit and two of four modes are compared nowhere.
  Also derives the front-face constant from `VkFrontFace`, so the follow-up's measurement and the specification agree,
  and lists the sentences the landings left behind. Adds no backlog entry.
- `graphics-2026-11-27-review-19.md` — the nineteenth pass: **the machinery rounds and the picture half**, twenty-three
  object families with one question each (the plan is §1 and is the page's own deliverable; §13-§16 are the four machinery
  objects the plan deferred, §17-§20 the four picture-half ones - the image cache's table and staging batches, dynamic
  rendering and the target record, shader reflection, and the host's paint loop - and §22-§26 the five areas those named
  next: the backend's memory tier and its eight small private units, `Device.cpp` outside the pass walk, the engine's
  threading half, the appfw surface above the paint loop, and the tests as oracles - all read line by line). Reads what
  review 18 says it did not walk - the frame
  machinery, the threading model, the backend's memory tiers - plus a re-read of the navigation landings and the tests
  that prove them. Twenty-two findings - the describe-once cache is guarded in `Geometry` and unguarded in `ShaderProgram`
  and `MaterialValues`, while the threading design cites `Geometry`'s lock as the reason shared content is thread-safe
  (highest value: one pattern, applied twice); `publish` / `unpublish` / `resolve` / `transientTarget` touch
  `FrameResources`, whose own contract says "no synchronisation is needed"; `bindPassContent` rewrites the storage
  `applyPlan` gates, without the gate; "does this pass write its target" is answered three ways and the scheduler's
  answer is false for a camera-less clearing pass, so a consumer can be ordered before the clear; `bindSnapshot` is
  permanent, its "empty handle clears the binding" means "draw nothing", and a binding is keyed by a scene address it
  outlives; an instance stream is keyed by a borrowed `Buffer` address with a restarting revision, so a recycled address
  inherits the previous object's bytes; the first-person keyboard look still orbits the eye while the mouse look does
  not, and the navigation page says the arrows travel; `test_graphics` compiles twelve private TUs unconditionally, so
  the engine's suite cannot run under ASan on Linux; a texture upload that fails mid-record destroys the image the
  caller's recording command buffer already names, and the frame submits that command buffer; a program with no vertex
  and no fragment module is cached as compiled and hands `vkCreateGraphicsPipelines` a null module; a mouse release the
  surface never sees leaves a button held, so every later hover steers the camera and repaints; a window frame whose
  submit or fence failed answers `Skipped` instead of `Lost`, because the give-back clears `window_acquired` before the
  present block reads it, so the swapchain repair never runs for the one failure a host must act on; that same path
  leaves the previous sampled frame's GPU time in the failed frame's answer; an engine shut down from its own frame
  thread (a diagnostic sink) leaves the pump pointing at a runner whose loop has exited, which accepts work and never
  runs it; and a `SceneView` destroyed while a frame is answered asks for a shape change the gate refuses, which a
  destructor can neither wait for nor retry, so its passes stay in the frame with a dead owner. Also records the
  ownership-vocabulary audit (no fifth spelling on the public surface), the corpus baseline, and the three rounds whose
  only finding is a sentence (`vk.window.
  presenter_missing` names the wrong cause; the third fill forgets a refusal the other two remember; one wait on the
  application thread is bounded at 250 ms and two take the five-second default). Adds no backlog
  entry; §27 lists the order.
  (The earlier triangle-tree two-frame unification and `.vbtp` persistence have been merged into
`design/graphics-geometry.md` 2.10 / F33, `design/geometry-bvh.md` 2.13 / F8 and
`design/robotics-io-design.md` F7.)
- `graphics-2026-11-28-review-20.md` — the twentieth pass: **review 19's five unread seams**, each asked one question -
  the window's swapchain rebuild, the device-choice filter against the enable list, the recorder's shadow diff, the
  pool's tests as oracles, and the appfw surface below the paint loop. Two findings, both in the rebuild: `acquire` asks
  `ready()` (no chain) before `needs_recreate` (rebuild it) while `createSwapchain` destroys the old chain as its first
  act, so one failed rebuild - a zero extent, a refused `vkCreateSwapchainKHR`, a refused depth-image allocation - ends
  the window for the rest of the session, and the `Z19` repair ("the next frame re-announces the size") cannot fire
  because a re-announced size only raises the flag the guard skipped (`Z23`, high); and `VK_SUBOPTIMAL_KHR` from the
  acquire is a SUCCESS that `acquire` treats as a failure - dropping the image and paying a device idle plus a full
  rebuild inside the same call - while `present` treats the same code as "presented, rebuild next time" (`Z24`). The
  other three areas read clean with the property that makes them so: the filter and the enable list are one statement per
  field and the capabilities are built from the values `pEnabledFeatures` carried; the recorder's shadow is reset exactly
  once per command buffer, with the two rules an edit would break written beside it; and the pool's cases assert numbers
  and not shapes. **Both were fixed the same day, in two places each** (§2.2 / §2.3 of the page): `destroySwapchain` raises
  `needs_recreate` wherever a chain is removed, `acquire`'s guard asks the window rather than the chain, and the frame walk
  asks a recorded frame for its image (the acquire, which repairs) while a warm-up still asks for the chain -
  `VkWindowPresentTest.ARebuildThatFailsIsRetriedByTheNextFrame`, red under each of the two guards mutated back. `Z24`'s
  branch rides on the same lines and has NO witness on this machine (no driver here answers `SUBOPTIMAL` from an acquire),
  which is why this round adds one backlog entry, `T72`, for that case.
- `graphics-2026-11-28-review-21.md` — the twenty-first pass: **resource lifetime in a dynamic scene** - every table the
  backend keeps between frames (geometries, programs, pipelines, instance streams, textures, upload batches, the memory pool,
  the frame scratch) asked one question: who can still name this entry, and where does the code learn that nobody can? One
  finding, high, in three tables: `ContentCaches`' geometries / programs / pipelines and `ContentImages`' textures end only on
  the host's `releaseContent`, and a shape revision is a NEW identity the host can never name again (a dropped object has no
  object left to hand the verb at all) - so a host that regenerates a shape leaks one entry's streams, the description and its
  own `Buffer<float>` per regeneration, which `FpsOverlay::writePattern` (and therefore `appfw`'s stats readout and the demo)
  does on every published rate change (`Z25`). Fixed at the rule the backend already stated for the instance stream
  (`N11`): an entry that holds its key ends at the frame end once the key has no other holder, now applied by
  `sweepUnheldGeometries` / `sweepUnheldPrograms` / `ContentImages::sweepUnheldTextures` beside the stream sweep, with one
  withdrawal body per table shared with `releaseContent` (`design/vk-backend.md` 2.25). Two new `VkResidencyTest` cases, three
  mutations (each arm red on its own assertion), and one wire case corrected whose assertion was about the leak itself.
  Two residuals recorded, neither fixed: a sampler cached by VALUE has no holder to ask (`Z26`), and a shape revision still
  re-uploads every channel because streams are per entry rather than shared by `StreamKey` (`Z28`, backlog `T74`). The
  content-lifecycle page's retired-mechanism names are backlog `T73`.
- `graphics-2026-11-28-review-22.md` — the twenty-second pass, the CONTENT side of the dynamic scene review 21 opened: the
  baked rows, the per-view memo, the publication and the light set asked what makes each stale and where the code learns
  that the content moved. Three findings, **all fixed the same day with four cases and four mutations**: `Scene::setVisible(false)`
  reached the collection, the bounding box and the ray walks but never the publication, so a hidden scene kept being
  published and drawn while every query said "nothing" (`Z29` - `ensureRows` now empties the table under the same flag,
  and `setVisible` no longer announces); `ensureRows` treated the ROOT's own content epoch as the baked table's identity,
  so a tree built by the same builder reached the same number - replacing the root answered `Unchanged` with the old
  tree's picture, a cleared-and-re-rooted scene could draw nothing forever, and the recorded raw node pointers outlived
  the dropped tree (`Z30` - the table records `baked_root_` and the publication compares one `RowsVersion{table, epoch,
  boxes, values}`, `table` moving on every rebuild and reset); and the edit batch's "picture the batch started from" was
  really "the cached publication", which the batch's own `clear`/`setRoot` discarded (`Z31` - inside a batch the answer
  is the previous PUBLICATION, the value `publish()` reports). §4 lists the eight mechanisms read and clean (lights as
  describe-time values, `refreshValues`, the rows' shares, the serial-keyed chunk sharing, the memo ageing, the store's
  sweep, the scene handle).
- `graphics-2026-11-28-derived-state-census.md` — not a review round: a read-only census of every value the module keeps
  between calls, asked three questions each (what is the key and where is it measured; who ends the entry; can the key
  name a dead thing). Every row is one of four shapes - a source-revision value, a content-side table keyed by identity
  plus a clock, a `(handle, revision)` key across the thread seam, an address key that holds what it names - except
  `Scene::lightSet`, whose key is a `(Light* address, revision)` pair that neither holds the address nor notices the
  list changing, so a replaced lighting can be served the old answer (`Z32`, fixed the same session with two cases and
  three mutation arms - one load-bearing, two depth; review 22 §4 had
  read this cache and asked whether an EDIT reaches the picture, not whether a REPLACEMENT can reuse the number and the
  address). Two rows are accounted for rather than gaps: the sampler cache keyed by value (`Z26`) and the
  `ResidencyTable` prototype, retired the same day with its acceptance rows repointed at the shipped mechanism's cases.
  The four shapes the census derived are now the normative rule `graphics-architecture.md` 2.20.
- `graphics-2026-11-28-review-23.md` — the twenty-third pass, on the LIVING CORPUS rather than the code: after the
  reference backend retired, five living design pages still stated its mechanism as current (rows reclaimed per epoch, a
  declaration index, a material arena, `StreamUploads` sharing, `PinnedResources`), so a reader met two answers to "how
  does residency end". All five were converted to the shipped rule (an entry holds its key; the frame end ends what nobody
  else names), `T73` was deleted, every replacement was checked against `ContentCaches` / `ContentImages` / `FrameScratch`,
  and one unwitnessed diagnostic the conversion exposed (`vk.content.material_texture_skipped`) was recorded as `T75`.
- `graphics-2026-11-28-review-24.md` — the twenty-fourth pass, the public ABSTRACTION surface against peer engines (wgpu,
  Diligent, Filament, three.js, assimp): device / frame driver / aggregate, the composition root, a frame as a value, a
  view, a material, ownership, and the asset→geometry conversion, one verdict each. Every seam already answers with a peer
  shape and states its deviation; `RenderBackend.hpp` lost the includes that named the pass model through it, and the one
  finding - a conversion reports a count where a peer names the cause - is backlog `T77`.
- `graphics-2026-11-28-review-25.md` — the twenty-fifth pass, the SHIPPED BACKEND's concepts: the unit map (which unit
  owns which fact, state and lock) written down, then each public promise checked at the unit that owns it. Two limits
  answered wider than the device can serve and were fixed - the colour-attachment ceiling was the API's 8 where Vulkan
  only guarantees 4 (`TargetTable::Limits`, with a portable case), and `max_line_width` was not gated on `wideLines` -
  and a point size has no reported ceiling at all (backlog `T78`, trigger: the point-cloud viewer).
- `graphics-2026-11-28-review-26.md` — the twenty-sixth pass, the seam review 25 §6 named: `BarrierPlan`'s transition
  vocabulary against `DynamicRendering`'s pass values, asked as ONE question - "which layout does this image hold at
  this point". The answer had one home for the barrier and a second spelling at every other consumer (fourteen raw
  `VK_IMAGE_LAYOUT_*` constants in seven files: rendering info, descriptors, copies, creation); every consumer now
  reads the table's row, `BarrierBatch` gained the dependency-only `order` verb so a pass' entry
  goes through the batch, `ReadbackStaging` takes the caller's layout instead of naming one, and
  `scripts/check_vk_layout_literals.py` (ctest `vk_layout_literals`) fails the next literal outside `BarrierPlan`.
- `graphics-2026-11-28-review-27.md` — the twenty-seventh pass, the seam review 26 §6 named: "which (set, binding) is
  each descriptor slot". The numbers were spelled in six places, and the drift had already happened - `BuiltinShaders.hpp`
  promised the shadowed deferred program at 5/6 while the generated text and the layout said 7/8. `ContentAbi.hpp` is now
  the complete table (all sets, bindings and counts, with `static_assert` guards), the layout creation / descriptor writes
  read it, the SDK promise states the real pair, and `scripts/check_vk_bindings.py` (ctest `vk_bindings`) compares the
  GLSL texts and the engine's generator against it (mutations on either side redden it).
- `graphics-2026-11-28-review-28.md` — the twenty-eighth pass, the seam review 27 §5 named: "what is this device's
  limit". Four parties answered it - `VkPhysicalDeviceLimits`, `Capabilities::Limits`, `TargetTable::Limits` and
  `DynamicRendering`'s stack arrays - and two findings came out: the extent ceiling was read by NOBODY (a target above
  `maxImageDimension2D` reached `vkCreateImage`, and the driver's refusal was reported as "see the memory report"), and
  the table's colour-attachment default was the API's 8 while its own doc called the API ceiling "never a substitute".
  `Capabilities::limits.max_target_extent` is the minimum of the five device dimensions, `TargetTable::ensure` refuses
  above it with `vk.target.extent_above_limit` and both numbers, the table's defaults are Vulkan's guaranteed floors, and
  the two limits that sit under the floor (push range 128 B, `kTextureSlots + 1` samplers) are held by `static_assert`s
  (mutation: the refusal loosened by one reddens exactly the new case).
- `graphics-2026-11-28-review-29.md` — the twenty-ninth pass, the seam review 28 §6 named: "what does the surface
  allow". Five of the swapchain request's fields were resolved inline in `createSwapchain`, one was never asked
  (`imageUsage` against `supportedUsageFlags`, VUID-01276), and one legal surface answer - the `VK_FORMAT_UNDEFINED`
  sentinel ("no preferred format") - was passed to the driver as an `imageFormat` (VUID-01273). `surfaceSwapchain` now
  resolves the answers into one `SurfaceSwapchain` value (format pair, extent, image count, composite mode) with
  `SurfaceRefusal` for the three refusals (`NoFormats`, `ZeroExtent`, `NoColorUsage`), `createSwapchain` fills the
  request from it, and `test_vk/WindowSurfaceTest.cpp` pins the branches no desktop produces (mutation: neutering the
  usage check or the sentinel substitution reddens exactly its own case). Same round: `T79` records a load-sensitive
  pass-timing witness.
- `graphics-2026-11-28-review-30.md` — the thirtieth pass, the seam review 29 §6 named: "what do the QUEUE FAMILY
  properties allow". The frame clock was gated on the device-wide `timestampComputeAndGraphics` floor while the
  chosen family's own `timestampValidBits` (0 = no support, 36..64 = supported) was read by nobody - so a device
  whose graphics family can write timestamps still left `FrameTiming` DISENGAGED and `GpuTimings` off. The family's
  answer is now read where the family is chosen and `queueWritesTimestamps(bits, period)` decides both the pool and
  the feature; the two copy answers (`minImageTransferGranularity` = (1,1,1), at least one queue) are recorded as
  pinned by the same `GRAPHICS_BIT` that selects the family, so the copy paths stay unchecked by construction
  (mutations: the floor weakened to `> 0` reddens exactly the 20-bit case, and disabling only the pool reddens both
  `VkPassTimingTest` cases - wgpu asks the same value the same way).
- `graphics-2026-11-28-review-31.md` — the thirty-first pass, a SIMPLIFICATION of the seam review 29 opened rather than
  a new one: the format pair was chosen by two sequential scans whose priority existed only as loop order (now
  `formatRank` and one scan), the "why a surface allows no chain" sentence was spelt twice while a FAILED format query
  was reported as "offers no formats" (now `surfaceRefusalSentence` is the one home, the query failure has its own
  sentence, and the list is resized to the count the listing call wrote), the class note claimed the first `acquire`
  builds the chain (`attach` builds it), `SurfaceSwapchain`'s "every field is one the surface states" was false for
  exactly three fields, and `imageIndex()` had no consumer (deleted). Three cases pin the rank and the sentences; the
  `>` -> `>=` mutation, the dropped rank-2 tier and a shared sentence each redden exactly their own case.
- `graphics-2026-11-28-review-32.md` — the thirty-second pass, the seam review 31 §6 named: "what does the memory heap
  allow". The pool read a memory type's heap only to cap its first block at an eighth of it, so a request above the
  heap became `vkAllocateMemory` with `allocationSize` above the heap - a valid-usage violation
  (`VUID-vkAllocateMemory-pAllocateInfo-01713`) - and `maxMemoryAllocationSize` (the platform's per-allocation ceiling,
  spec floor 1 GiB, "even if there is more space available in the heap") was read by nobody, so a resource above it
  answered "out of memory" although no release can help. Both facts are now one `ceilingOf`: requests above it are
  `BeyondAllocationLimit` before the driver is asked, every block is clamped inside it, the report carries the ceiling,
  and each refusal's lead clause is a tested value (`memoryRefusalClause`) instead of a literal per switch arm. Six
  mutations (guard off, `>=`, clamp off, heap-only ceiling, missing clause, 0 read as a ceiling) each redden exactly
  their own case; `test_vk` 267 / 48.
- `graphics-2026-11-28-review-33.md` - the thirty-third pass, the seam review 32 §6 named: "what may a `VkBuffer`
  be". A buffer was created in three spellings (the factory, a verbatim copy in `ContentImages`, an inline sequence in
  `ReadbackStaging`), and none consulted `maxBufferSize` (`VUID-VkBufferCreateInfo-size-06409`, spec floor 1 GiB) or the
  zero-size rule (`-00912`). The factory is now the one creation site (its own `HostBuffer.hpp`, so a low-level unit
  includes it without the content ABI), the pool answers both size rules (`acceptsBufferSize` -> `BeyondBufferLimit` /
  `InvalidRequest`, reported with the ceiling), the readback maps them to `Unsupported`, the uniform descriptor ranges
  are a compile-time floor assertion, and ctest `vk_buffer_creation` keeps a second `VkBufferCreateInfo` out (comments
  stripped: the first version counted ten findings, all in prose). Six mutations plus a gate probe redden exactly their
  own cases; `test_vk` 272 / 48.
- `graphics-2026-11-28-review-34.md` — the thirty-fourth pass, the first that reads the WHOLE graphics module and its
  shipped backend against peer engines rather than one seam: the abstraction map (frame submission, pass graph, binding,
  pipeline state, lifetime, capabilities, error reporting, module ABI, shader input, attachment load/store) and one live
  defect — `Capabilities::Limits` gained `max_target_extent` in `9c2d3b47` while `VN_RENDER_BACKEND_ABI_VERSION` stayed
  `3u`, and `capabilities()` returns the struct BY VALUE, so a stale module hands back the shorter layout and the host
  reads a garbage ceiling. Fixed as `4u` plus an append-only surface gate (`scripts/check_backend_abi.py`, ctest
  `backend_abi`: 57 contract headers, 758 declarations; a field added at a frozen revision and a header/baseline
  disagreement are each red, then restored). The `Limits` class note now states which fields are refused and which are
  clamped; `T80` (group + per-attachment load/store) and `T81` (source-only shader input) are recorded.
- `graphics-2026-11-28-review-35.md` — the thirty-fifth pass, a measured symptom in the cold path review 34's
  census did not classify: `detail::PassCost` joined the last answered frame's per-pass cost to the frame table
  BY THE PASS NODE'S ADDRESS, and a whole-session plan removes a row before its replacement is allocated, so
  the allocator hands the removed node's block to the successor - the new row reported the removed pass' 2251 us
  although it had never run. The join is now the row's registration ticket (`Slot::registration`), the same
  identity the deferred take-back uses; `2.20` gains the fifth spelling and `graphics-threading.md` 2.12 no longer
  claims "BY PASS IDENTITY". Witness red-first at 2251 vs 0 with the address-reuse precondition asserted; the
  join mutation reddens both cost cases.
- `graphics-2026-11-28-review-36.md` — the thirty-sixth pass, the full-screen ABI's binding list read as a rule: the
  source's DEPTH slot (`kFullscreenSamplerBindings`' fifth binding, `graphics-rendering.md` F14's "depth follows") was
  declared by the constant, the set layout and three design sentences, and never bound - a full-screen program reading
  it sampled the 1x1 white stand-in, silently. The depth picture is now bound after the colour attachments (and moved
  to the sampled layout like the shadow map); the same pass corrects F13/F14's two retired-reference-backend claims
  (narrowing, imported sources) and records them as `T82`. Witness red-first at (255,255,255,255) against a written
  depth of 0.25, green at (64,0,0,255) for both a one-colour and the four-colour G-buffer source; mutations on the
  binding, the layout move and the slot arithmetic each redden it.
- `graphics-2026-11-28-review-37.md` — the thirty-seventh pass, the other half of the full-screen binding list:
  `byTexture` on a full-screen pass was resolved, ordered and held alive by three SDK statements that promised it is
  sampled - and the recorder had no slot for it, so the binding read the 1x1 white stand-in, and a declaration the
  five-sampler span had no room for was dropped without a report. The frame head now resolves the pass' imports
  (`ContentCaches::resolveImports`) and the recorder places them after the source's picture set in declaration order;
  an import that cannot be bound is reported (`vk.content.screen_import_skipped`). Witness: the import at binding 1 of
  a colour-only source, at binding 2 behind a depth picture, a declared `ClampToEdge` reading the edge texel, and the
  no-room declaration reported once; four mutation arms (present flag, head call, slot arithmetic, sampler state) each
  redden exactly their blocks. Backlog `T82` is closed.
- `graphics-2026-11-29-review-38.md` — the thirty-eighth pass, `AttachmentPolicy`'s own note read as a contract: it
  described the RETIRED vsg backend's window mechanism (one render pass instance per frame, a scissored depth clear
  at the pass' viewport, a later colour clear refused as `UnsupportedRequest`) while the shipped backend honours the
  same rule on both target kinds - the frame's first window pass clears whatever it states (the acquired image holds
  nothing a pass may keep), and a later pass keeps or resets each dimension by its own policy, a colour clear
  included. The note states that rule now, the whole-attachment clear has one home (`PassDesc::clear_depth` points at
  it), and the long-dead `FrameRecorder` reference is gone (`vk-backend.md` `D15` records the scissored clear as not
  carried over). Witness: `VkWindowPresentTest.ALaterWindowPassKeepsOrResetsTheColourByItsOwnPolicy` (keeps / resets
  / a first pass that cannot keep); three mutation arms (`window_written` forced false, forced true, the group clear
  dropped) redden one block each.
- `graphics-2026-11-29-review-39.md` — the thirty-ninth pass, the other homes of the load rule: the user guides and
  `RenderArea.hpp`'s note justified "one area, one picture" with the same retired mechanism review 38 removed from
  the SDK ("the backend keeps only the first clear", "the swapchain's ONE clear means the presenting pass' policy
  starts the frame"). The shipped rule: several passes may draw one window (overlays do), the frame's first window
  pass clears both attachments whatever it states, and the area owns only WHICH pass is the picture - input
  routing, size, `presentingPass()`; the deferred chain's presenting pass is a fullscreen copy that states no clear.
  Statement-only (behaviour and its witnesses were right): `RenderArea.hpp`, `docs/guides/graphics.md` §3.11,
  `docs/guides/render-views.md` intro / §6; `T80` / `T81` re-examined and left trigger-gated.
- `graphics-2026-11-29-review-40.md` — the fortieth pass, §2.27's rule (a device limit is read once and refused
  against) against the backend's SECOND kind of image: `ContentImages` passed a texture's raw extent into
  `vkCreateImage`, so a texture above `maxImageDimension2D` / `maxImageDimensionCube` was a spec-invalid call
  (VUID-00944 / -00945) whose failure read as a memory problem - measured red-first as one `InitFailed` (the
  validation layer) and no named report. `Capabilities::Limits` gained `max_texture_extent` (min of the two shapes'
  answers, ABI `5u` + baseline), the image cache refuses above it with both numbers in the sentence, and the same
  case closes T75: the failed slot's presence bit stays clear and the probe draws the material's factor, not the
  stand-in texel. Mutations: check off / numbers dropped / every bit forced set each reddens its own assertion.
- `graphics-2026-12-02-review-41.md` — the forty-first pass, on the frame model as a system, the three-dimensional
  conventions, and the sentences that name mechanisms: four correctness defects - a multisampled target's sample
  buffers are stored `DontCare` by every pass while the next pass loads them (the forward recipe draws three passes
  into one picture), one transient identity declared with two shapes releases the first pass' target mid-compile, a
  transient without an extent is sized in logical pixels although `Target::extent` is device pixels, and
  `PassChain::restate` writes the row before a refused `apply()` - plus four one-owner edges (the light overflow is
  never reported, the deferred background has two colours, the shadow camera clamps a spot to 85° while `Light`
  accepts 90°, and a viewport-less collection is cached as viewport-insensitive), and two documentation/gate
  defects (SDK comments name removed setters and the old ascending-order scheduler; the 2026-12-02 comment
  conversion duplicated `@brief` in 43 source files). Also records what is NOT a defect (the per-row transparent
  sort box is the `N10` object-level boundary, the input events' mixed units are documented, and the chat pass'
  `packLightBlock` count was withdrawn), the industry gaps with their triggers (no IBL, no 1/π diffuse term,
  unitless lights, shadows, tone mapping, world precision, no stencil/clip plane), and the batch plan `R41-1`-`R41-4`.
- `graphics-2026-12-03-review-42.md` — the forty-second pass, on the enforcement point every closed-set rule names:
  the build compiles with **no warning flags** (`CMAKE_CXX_FLAGS` empty, no `-Wall`/`-Wswitch`, MSVC gets no `/W4`), so
  the default-less switches that `StateMapping.hpp` and `graphics-rendering.md 2.12` cite as "the compiler points at
  this file" are silent, and "0 warnings" in earlier rounds is vacuous; two `VkPhysicalDeviceLimits` fields are consumed
  without being read (`maxSamplerLodBias` reaches `vkCreateSampler` unclamped, `maxSamplerAllocationCount` bounds an
  unbounded sampler intern) under `vk-backend.md 2.27`'s claim that the census is complete; `~RenderEngine` calls
  `shutdown()`, which is legitimately refused from the engine's own frame, and then destroys a pump whose runner cannot
  join itself (a joinable `std::thread` terminate that names nothing, where `appfw-eventbus.md` §6.3 states the same
  limit for `~EventBus`); `deferTakeBack` is `noexcept` over a `push_back`; `kColorFormats` is a literal array with no
  relation to its enum and the full-screen set writes `kTextureSlots` descriptors into a `kFullscreenSamplerBindings`
  layout (review 40 §5's examined-not-scheduled item, given a batch); plus `Camera::setPerspective`'s unenforced
  `zNear > 0`, the stale README counts (62/130 against 64/131), `D32`'s silent float substitution, and the up-axis gap
  that lives only in `graphics-navigation.md 9.2`. Also withdraws one chat claim (a truncated grep said
  `setBackgroundMap` had no consumer; the demo and a case call it) and records what held (the seam, the single
  `writesTarget()` predicate, the depth-promotion key, the T74 stream shape). Batch plan `R42-1`-`R42-4`.
- `graphics-2026-12-10-review-43-content-updates-and-residency-granularity.md` — the forty-third pass, on the five
  transitions a dynamic scene makes to a geometry/buffer (geometry revision, buffer revision, buffer replacement,
  buffer removal, buffer destruction) and the granularity of the update and reclamation they drive. States the machine
  as built (identity → announcement → rebuild → end → cost) and the caller's obligation table; records what holds
  (not-drawing is not releasing, the geometries-before-streams sweep, the borrow rule, the box refresh for byte
  edits, one upload per revision) and nine findings: **F1** the four sweeps' holder probe cannot subtract a second
  `RenderDevice`'s entry, so a host that drops content drawn by two devices leaks both entries (and the buffers the
  descriptions hold); **F2** `releaseContent(Geometry)` drops vertex/index uploads but not instance-transform uploads,
  against its own comment and `vk-backend.md`; **F3** that same verb BUILDS a description to find its key (and is
  documented "any thread" above, "between frames" below); **F4** a stale binding still counts as a reader, so an
  edited-then-not-redrawn geometry keeps its superseded upload; **F5** one refused fill poisons the geometry's
  revision until `releaseContent`; **F6** a geometry release walks the table once per channel + primitive; **F7** the
  whole-buffer upload and whole-entry copy are stated costs; **F8** three sentences that no longer match the code
  (`setInstanceTransforms`' per-frame re-upload claim, `hostHoldsLiveCopy`'s "host" wording, the two release threading
  contracts); **F9** `removeBuffer` does not remove the attribute from the drawn shape until `bumpRevision`. Test gaps
  listed (no `removeBuffer` case, no primitive-carried instance stream in a release, no two-device case). Backlog
  `T97`–`T103`.
- `graphics-2026-12-10-residency-lifetime-proposal.md` — the design proposal that supersedes review 43 §9's group as
  the primary shape, now in its fourth revision: **a death the value states, a framework lease that carries it,
  bindings that count the readers**. A cache entry stops HOLDING its key and holds a `Lease` of it: the four values a
  table is keyed by (`GeometryDescription`, `ShaderProgramDescription`, `Texture`, and - the one place the backend
  reaches below `graphics` - `Buffer`) announce their own end from their destructor body into the
  `detail::LeaseCell` they own, which is the framework's existing answer (`base/core/sdk/vine/Lease.hpp`, already
  minted by `RenderEngine` and held by `OutputRegistry`/`PassRegistry`/`SceneView`/`DiagnosticsHandle`). The death is
  **one release store and nothing else**: no callback, no queue, no lock, no list - N holders are N handles over ONE
  cell, so there is no registration to forget and an entry that ends for a non-death reason simply drops its handle;
  a notifying destructor would instead re-enter the device cache lock the frame head holds (`Device.cpp:1949`,
  `ContentCaches.cpp:1544`/`:1660`) or form an ABBA pair with the content mutex. Reclamation is the four existing
  frame-end walks asking whether the lease is empty (plus one staleness comparison for streams), with
  `hostHoldsLiveCopy` and the census deleted; `N11` / `ADR-2026-11-09` are superseded (the in-tree statement is
  `decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`); the instance slice is
  deliberately NOT a geometry binding (a draw argument - `D13`) and lives with its buffer; `releaseContent` reads the
  cached value (never builds). The framework half, all four watched values and the release path are
  **implemented** (B0, B1a, B1b, B2): the cell's target is atomic behind the owner-side verbs
  `announceAlive`/`announceDead` (`LeaseTest` 8/8, ThreadSanitizer clean), `Buffer` mints a lease, `StreamEntry` holds it
  instead of a share, the three remaining values (`GeometryDescription`, `ShaderProgramDescription`, `Texture`) own a cell
  and their entries keep only the scalars they need (`ProgramCensus` deleted), every lookup validates the lease, and
  `hostHoldsLiveCopy` is gone; `releaseContent` reads `cachedDescription()` (a `peek`, never a build) and the stream walk
  clears a stale binding copy-on-write before withdrawing it. Closes `F1`-`F6` by construction, `F6` (two devices, one
  value) having landed with its witness in `B3` - `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue`;
  §2.2.1 counts what is leased (four values - the other 22 types pay nothing at all, because
  the cell is the watched types' own member and not the counter's); §2.8 puts the announcement in the destructor body and
  prices the base/mixin alternatives (`D16`). All four batches are done (B0 framework, B1a streams, B1b the three values
  + walks, B2 release + staleness, B3 the ADR, the threading rule and the two-device case); rejected: group/count, ids + registry (the liveness query is the global registry
  lock), weak `RefCounted` handles, `shared_ptr` values, a verb on `RefCounted` (`D8`), an observer list or a
  lock-free subscription stack (`D15`), an owner-side mixin (`D16`), an `InstanceBinding`, the notify-on-death queue
  (`D14`), `releaseAllContent`, OSG's live rendering. **§9.4 lists the six questions a review session should argue**
  (the `Buffer` cell's allocation first).
- `graphics-2026-12-10-review-44-residency-design-critique.md` — the audit of that proposal, and the reason it exists
  in its revised form. States the decision frame the draft was missing (observation has exactly three homes - in the
  object, in a side table, in the identity - and a counter cannot be repaired because it necessarily contains the
  cache's own shares), then records thirteen findings: **A3** is fatal - `C6` lets the last release run inside
  `DescriptionCache::get()` under the content mutex while the frame head holds the cache lock (`Device.cpp:1949`,
  `ContentCaches.cpp:1544`/`:1660`), so a reclaiming callback deadlocks on the same thread and forms an ABBA pair
  across two; **A5** the instance slice cannot be a binding on a revision-keyed entry; **A2**/**A6** `D4` and `D3`
  argued against the wrong artifacts (a weak reference CAN express the event; the repo already has `ContentRef` and
  a generational registry - the real blockers are per-object cost and the registry's global lock); plus the layout
  cost of a notice, `Texture` being an object not a value, the per-device release asymmetry, `T6` not being able to
  fail as claimed, and two sentences that contradicted the code. Adds backlog `T104`/`T105` (two keys for one
  program identity; `GeometryDescription` names no id). Its §5.1 records the third revision: the reclamation moved out
  of every destructor (flags only), `Buffer` joined as a watched value, and the capability landed in `RefCounted` - one
  pointer, block on first `watch` - after a separate `Watchable` base was priced and set aside (`D8`). Its §5.2 records
  the fourth: the capability is the framework's own `Lease` (`base/core/sdk/vine/Lease.hpp`), the atomic cell is
  implemented, `D8` is reversed and `D15`/`D16` price the observer list and the owner-side mixin.
- `graphics-2026-12-15-review-45-3d-semantics-and-api.md` — the forty-fifth pass, the 3D review at
  the current tree: what conventions held since review 11 (world Z-up, SDK clip fold, inverse
  transpose normals, glTF metallic-roughness), then nine findings at the asset and material
  boundary: the texture-slot kind/colour-space contract is documented but unchecked anywhere (F1);
  the model/material import schema cannot carry textures, alpha mode, occlusion, lights or cameras
  (F2); no mip-chain generator exists while the default sampler asks for mips (F3); a mirrored
  placement makes the pick normal point inward (F4); vertex-colour alpha is dropped before coverage
  (F5); a second ambient light silently replaces the first (F6); the spot-cone ceiling is set by the
  shadow camera and clamps silently at 85° (F7); glTF map scalars and two-sided ownership are
  missing from the material model (F8); and the light loops hardcode 8 while `kMaxLights` is stated
  as the one capacity number (F9). Also records architecture observations (frame compiler vs render
  graph, shadow metadata on `RenderTarget`, `SceneView` as facade, missing render-to-texture bridge,
  asymmetric perspective frustum, push-range-only host shader contract) and adds backlog
  `T108`–`T116` (`T108` and `T110`–`T116` fixed in the 2026-12-15 batch; `T109` remains open).
- `graphics-2026-12-20-review-46-architecture-and-partition.md` — the forty-sixth pass, the architecture audit after the
  Stage A/B split: one ownership axis held (device-shared state in `DeviceCore`, per-frame state in `FrameDriver`,
  three independent content units under one lock proof, resolver/recorder split, `PassTarget` over two target kinds);
  the two central flows are still single functions (`Device::initialize()` 801 lines, `FrameDriver::executeFrame()`
  642 lines — `T117`, fixed by the follow-up refactor B1–B7 and deleted), stale includes and a transitive dependency
  after the split were fixed, `HostBuffer.hpp` was added to the E2 graphics-free gate (C10), and FrameScratch's
  pool/ring constants moved out of `ContentAbi.hpp`.
- `graphics-2026-12-20-review-47-semantics-framework-and-ownership.md` — the forty-seventh pass, the audit of the
  day's graphics and vk-backend changes (material-value model, Stage A/B split, B1–B7, mechanism move out of the SDK,
  uncommitted alias removal): what holds (five-name material vocabulary, one owner per device state, one lock proof,
  SDK contract restored at ABI 38u; build + `test_vk` 314 / `test_graphics` 798 + 18 gates re-measured), then eight
  findings — the `completion_` sentence typo from the field-rename sweep (F1), review 46 citing an unreachable B7
  hash (F2), `DeviceWindows` carrying the creation intent twice (F3), a transitive `FrameDriverId` include after the
  alias removal (F4), the unlocked `presenting_` bool read from any thread (F5, carried over), one code with two
  severities bypassing its episode (F6), M0-era comments in the new units (F7), and references left behind by the
  day's removals (F8). All eight findings were fixed in the follow-up batch (2026-12-21); no public API or ABI
  changed.
- `graphics-2026-12-21-review-48-publication-window-and-dynamic-state-parity.md` — the forty-eighth pass, the wrap-up
  audit of the same vk-backend work after review 47's fix batch: F1 `capabilities()` still read the rest of
  `Capabilities` unlocked while bring-up/teardown wrote it (N6) — now `DeviceCore::publishCapabilities` /
  `capabilities` under `caps_mutex`; F2 `SessionOpen::createDevice()` read `DeviceDesc::presentation` instead of
  `DeviceWindows::ownsWindow()`; F3 the bring-up attach refusal bypassed `reports_.attach` and three fallback
  sentences disagreed; F4 living headers and design pages still named removed recorder/cache/planner members and
  `FrameSnapshot`, and `DeviceWindows::close()` claimed to end the creation intent it keeps; F5 the handle-missing
  witness covered only the ask-after-bring-up order (added `AHandleDeviceAskedBeforeBringUpWarnsOnce`); F6 the
  dynamic-state list parity lost its vsg test at T60, restored as `scripts/check_vk_dynamic_states.py` (ctest
  `vk_dynamic_states`). No public API or ABI change; `test_vk` 316 cases.
- `graphics-2026-12-22-review-49-structure-concepts-and-boundaries.md` — the forty-ninth pass, a structure / concept
  pass over the same backend at `dba46baa`: what holds (the review-46 ownership axis, the three independent content
  units, one lock proof, the acyclic include graph), then seven findings — `TargetTable::ensure`'s ten repeated
  episode-report blocks (F1, now one `refuseTarget` template with a lazy sentence; 347 → 303 lines), the two readback
  verbs' duplicated wait ritual (F2, now one `readImage<T>` with per-verb policy callables), three report values
  defined twice with hand copies (F3, now `DeviceReports.hpp` + aliases), `ContentGeometry` spelling
  `ContentImages::BatchId` as bare `uint64_t` after T67 (F4, now shared `ContentBatch.hpp` / `ContentBatchId`),
  unused includes and quoted include drift (F5), twelve copies of the host-verb gate + re-entry pair (F6, now
  `DeviceCore::enterHostVerb`), and the module's M1–M13 / "reference backend" narrative plus one diagnostic sentence
  naming M2 (F7). All fixed; no public API or ABI change; `test_vk` 318 cases, 18 gates green.
- `graphics-2026-12-22-review-50-naming-semantics-structure-performance-conventions.md` — the fiftieth pass, a
  naming / semantics / structure / performance / conventions pass over the same backend: F1 `FrameHead`'s packet and
  plan storage was destroyed by `clear()` every frame (measured 2 heap allocations per steady frame while
  `storageGrows()` stayed flat; now retained storage + live counts + span accessors, 0 allocations, plus the new
  `VkFrameHeadTest.AFrameHeadKeepsItsPacketAndPlanStorageAcrossFrames`); F2 `ContentDraw::record` folded the camera
  projection per command and resolved the dynamic state twice per command (now once per packet and once per command);
  F3 `FrameGate::Shared` / `Exclusive` are one `Lease<shared_side>` template behind the two public aliases (374 → 339
  lines); F4 `residence()` / "the residence table" renamed to the SDK's `residency()` / "residency table" across the
  module, tests and two living pages; F5 six private fields gained their trailing `_` and four `[[nodiscard]]` markers
  on pure queries / one sibling release verb were removed; F6 the dead `recordFrame` / `presentFrame` parameters, the
  `FrameScratch::uniformSize()` doc (1232 bytes vs a 1280-byte slice), a malformed `Device.hpp` brief line and "three
  numbers" (five) were corrected. No public API or ABI change; `test_vk` 319 cases, 18 gates green.
- `graphics-2026-12-23-review-51-code-structure-main-body-clarity-framework.md` — the fifty-first pass, a code
  structure / main-body / clarity / framework-level pass over the same backend: F1 `TargetTable::open()` re-armed
  only nine of ten refusal episodes (the missing `borrow_unreadable_report_` swallowed the next session's refusal;
  counts said eight / nine / seven), now one `TargetTable::Episodes` aggregate with `rearmAll()` and a regression case
  `VkContentTargetTest.ATargetRefusalEpisodeRearmsInTheNextSession`; F2 `DeviceCore::noteMemoryRefusal`'s eight
  repeated episode-report blocks became one local helper; F3 `FrameDriver`'s three claim-conflict report blocks and
  three packet-refusal report blocks became `reportClaimConflict` / `reportContentRefusal`; F4 `FrameHead`'s
  retained-storage mechanism stated twice became one private `SlotStorage<T>` template; F5 the plugin metadata called
  the shipped backend a learning / non-production one, `Plugin.hpp::load` called `context` unused while consuming
  `ensureDataDirectory()`, `BackendFactory.cpp` and `Plugin::load` registered two `vk` factories, and the design
  said `unload` unregisters — metadata, docs and the single `Plugin::load` registration corrected (tests install their
  own `Registrar`), design §4.2 updated; F6 the two `Device::releaseContent(Buffer<...>)` overloads share one private
  `releaseStreams(const void*)`; F7 removed dead `ContentCaches::imageProgress()`, fixed `rearmFrames` / reference-
  recorder / three-residency-kinds statements; F8 sorted three include lists and realigned touched declarations. All
  fixed; no public SDK API or ABI change; `test_vk` 320 cases, 18 gates green.
- `graphics-2026-12-23-review-52-naming-concepts-code-structure-3d-conventions.md` — the fifty-second pass, a naming /
  concept / code-structure pass against Vulkan 1.3 and 3D conventions: F1 P2 `memoryRefusalSentence` reported a
  `MemoryPurpose::Stream` refusal as host-visible memory although `Stream` resolves to the largest device-local
  heap, now one exhaustive `memoryPurposeClause` per purpose plus a `DeviceCore` sentence regression case; F2
  `DeviceClock` (the submission watermark) collided with the GPU timestamp "device clock" / "frame clock" -> renamed
  `SubmissionTimeline` (file, member, mutex, includes, tests and living pages; unused `timeline()` accessor removed),
  with `FrameTimeline` prose no longer claiming "frame clock"; F3 `DynamicState` duplicated the resolved state, lost
  test-off/write-on depth in a `DepthPolicy` projection and claimed a dynamic topology no command writes -> faithful
  `DepthState` snapshot consumed only by `recordCallState`, topology identity in `PipelineKey`, new
  `CoreKeysTest.TheDynamicSnapshotCarriesEveryCommandStateAndNoTopology`; F4 `createArea` -> `createSurface`
  (`createXcbSurface` / `createXlibSurface`) and `DeviceWindows::surfaces_` -> `targets_`; F5 `MemoryUsage` /
  `MemoryKind` -> `MemoryPurpose` / `MemoryTiling` (`usage` / `kind` fields and parameters -> `purpose` / `tiling`);
  F6 `PassAttachmentOps` parameter `load` -> `ops` and `AttachmentPolicy` parameter `clear` -> `policy`; F7 one
  1x1 image named "stand-in" in prose/code and "fallback" in the API -> `StandInViews` / `ensureStandIns` /
  `standInView` / `standInCubeView` / `standInSampler` and head fields, frozen `vk.content.stand_in_missing` kept;
  F8 stale render-pass/framebuffer comments, the wrong subpass-attachment sample-count comment, `planTarget`'s
  fresh-set `Bootstrap` note, "six episodes", "three clocks" and the design's upload-before-render-pass wording
  corrected. All fixed; no public SDK API or ABI change; `test_vk` 322 cases, 18 gates green (2 environment skips).
- `graphics-2026-12-23-review-53-class-structure-main-body-and-best-design.md` — the fifty-third pass, a class
  structure / main body / industry design-discipline pass over the same backend: F1 P2 `MemoryAllocator` called its
  failure sink under its own mutex and `TargetTable::ensure` called its report sink under `map_mutex_` (a host
  diagnostic route may call back into the pool/table -> self-deadlock), both now build the report under the lock and
  invoke a copied sink after unlocking (`TargetTable::ensureLocked`), with two deadline-bounded re-entry cases; F2 P2
  `HostBuffer::createBuffer` dropped the allocation's `MemoryRefusal` and `ReadbackStaging` classified a permanent
  ceiling as `Failed` instead of `Unsupported`, now forwarded through the same `refusal` and tested; F3 one
  `FrameDriver::FrameRun` replaces `Run` + `FrameTokenCloser` and `prepareFrame`'s three local guards (and the dead
  `recordFrame(Run&)` parameter is removed); F4 removed the unreachable `TargetPlan` depth policy
  (`DepthFacts` / `DepthPlan` / `depthPlan`) and `TargetInstance::{generation, attachments_invalidated}`; F5
  `WindowTarget::createSwapchain` cleans up a partially built chain after every post-create failure and `acquire`
  preserves a failed rebuild's cause (the existing rebuild-failure case now asserts the `vk.window.acquire_failed`
  sentence names the pool's refusal); F6 `SessionOpen::choosePhysicalDevice` extracted a file-local
  `probeCandidate` / `reportFloorRefusal` pair so the bring-up loop reads filter-then-rank; F7 P2 `Device::handles` /
  `debugMarkers`, `recordingNumbers`, `frameHeadStorageGrows` now take `recordingNumbers`, `frameHeadStorageGrows` now take
  `enterHostVerb` and refuse from inside a frame (the extended concurrent-frame case checks all of them), while
  `frameReport()` stays the documented concurrent read over closed books; F8 `ContentPlanner::ResolveContext` bundles
  the lock proof / command buffer / batch / admissions / tally once for its four verbs. All fixed; no public SDK API
  or ABI change; `test_vk` 324 cases / 49 suites (322 pass, 2 environment skips), 18 static gates green.
- `graphics-2026-12-23-review-54-performance-bugs-and-3d-standards.md` — the fifty-fourth pass, a performance / bugs /
  3D graphics standards compliance pass over the same backend: F1 P2 `planTarget` ignored `TargetDesc::sampled_depth`,
  so a `RenderTarget::setDepthPromotion` change after a build never rebuilt the target (`planTarget(TargetDesc, bool,
  TargetDesc)` now rebuilds on that difference; `VkDeferredTest`/`CoreTargetPlanTest`); F2 P2 1x1 stand-ins were
  published on record, so a concurrent driver could bind a view whose copy lived only in another driver's unsubmitted
  command buffer - pending copies are now per-batch (`Batch::stand_ins`) and published only in `batchCompleted`
  (`VkStandInTest`); F3 P2 `MirrorClampToEdge` samplers never queried/enabled `samplerMirrorClampToEdge`
  (`VUID-VkSamplerCreateInfo-addressModeU-01079`) and are now enabled when offered or refused through
  `vk.content.sampler_skipped`; F4 P2 `PolygonMode::Line/Point` were emitted without `fillModeNonSolid`
  (`VUID-vkCmdSetPolygonModeEXT-fillModeNonSolid-07424`), now clamped to `FILL` by `StateMapping::polygonMode(mode,
  fill_mode_non_solid)`; F5 P2 texture creation ignored device format features, now gated by
  `textureFormatFeatures` / `supportsTextureFormat` before `vkCreateImage`; F6 P2 per-pass `PassTarget` /
  `TargetTable` compatibility and target descriptors were copied per claim, now borrowed/cached/reused; F7 P3
  repeated vertex/index buffer binds were reissued per draw, now shadowed (`RecordingNumbers::buffer_binds`). All
  fixed; no public SDK API or ABI change; `test_vk` 331 cases / 50 suites (330 pass, 1 environment skip), 18 static
  gates green.
- `graphics-2026-12-23-review-55-performance-maintainability-extensibility.md` — the fifty-fifth pass, a performance /
  maintainability / extensibility pass over the same backend: F1 P2 `ContentGeometry::progressLocked` walked every
  resident stream on each `contentNumbers()` call (twice per frame under the content lock), now incremental live
  counters (`VkResidencyTest.AFrameWithManyDistinctStreamsUploadsEachOnceAndCountsThem`); F2 P2 `samplerFor` linearly
  scanned the sampler vector, now a hash table keyed by `Sampler` with zero-normalized float hashing
  (`VkContentImagesTest.SamplerCacheReusesEqualStatesAndRefusesInvalidOnes`); F3 P2 both caches' per-batch pending
  uploads were vectors scanned per draw, now hash maps keyed by `ContentRef` / `StreamKey`
  (`VkContentImagesTest.TwoTexturesInOneBatchAreBothPendingAndPublished`); F4 P2 `FrameScratch`'s set cache was a
  `std::map` with no eviction at capacity (T69), now a hash map with a `max_cached_sets` capacity parameter and
  least-recently-used stale-entry eviction that never evicts a set used in the current frame
  (`VkFrameScratchTest.AFullSetCacheEvictsAStaleSetButNeverOneUsedThisFrame`); F5 P2 `resolveTextures` resolved the
  frame-level stand-ins and shadow sampler per draw packet, now once per `FrameHead`
  (`VkContentPlannerTest.FrameLevelTextureFactsAreResolvedOncePerHead`); F6 P3 `ContentDraw::record` /
  `recordFullscreen` duplicated their per-call prologue, now one `CallSetup` / `setupCall` helper. All fixed; no
  public SDK API or ABI change; `test_vk` 336 cases / 53 suites (335 pass, 1 environment skip), 18 static gates green.
- `graphics-2026-12-23-review-56-indexed-caches-and-allocation-hot-paths.md` — the fifty-sixth pass, a performance /
  scalability pass over the same backend: F1 P2 `ContentPrograms::withdrawProgram` walked every resident program and
  pipeline per identity, now grouped by identity in `program_variants` / `program_pipelines`
  (`VkResidencyTest.ReleasingAProgramWithSeveralVariantsDropsEveryVariantAndPipeline`); F2 P2
  `ContentImages::progress` walked every batch's pending uploads on each `contentNumbers()` call, now incremental
  pending totals (`VkContentImagesTest.PendingTotalsFollowCompletedAbandonedReleasedUploads`); F3 P2 texture promotion
  scanned every resident texture for the same id on first uploads, now a `resident_by_id` index
  (`VkContentImagesTest.ManyTexturesInOneBatchPromoteAndReplaceByIdentity`); F4 P2 `MemoryAllocator::takeAt` allocated
  a temporary `std::vector<Range>` per slice, now split in place (`VkMemoryAllocatorTest.ExactFitAndLeadingSplitsKeepOneBlockAndReleaseCleanly`);
  F5 P3 `MemoryAllocator::blockOf` linearly scanned blocks on map/release/hostVisible, now a `blocks_by_id` index
  (`VkMemoryAllocatorTest.BlocksAreFoundByIdAfterGrowthAndRelease`); F6 P2 every stale stream or released shape buffer
  rescanned all geometry bindings, now batched (`VkResidencyTest.SweepingDeletedGeometriesWithdrawsEveryStreamAndBinding`).
  All fixed; no public SDK API or ABI change; `test_vk` 342 cases / 53 suites (340 pass, 2 environment skips), 18 static
  gates green.
- `graphics-2026-12-23-review-57-bug-and-design-defect-audit.md` — the fifty-seventh pass, a bug / lifetime / design-defect
  audit over the same backend: F1 P2 borrowed depth was pinning released lenders, self/chained borrows built invalid
  records, and an unbuilt record returned as a `Repair/Bootstrap` placeholder (now weak lender + `PassTarget` frame hold,
  refused borrow graph, built-lender extent, `planTarget` answers `Rebuild` for an unbuilt record); F2 P2 depth readback
  followed the live borrow declaration instead of the built record (`Peek::borrowed_depth`); F3 P2 allocation reports
  re-entered the target-table map lock (thread-local `MemoryFailureBatch` + `deliverFailure` outside the lock); F4 P2 a
  stale `MemorySlice` copy could free a reallocated range (per-allocation generation token); F5 P2 skipped passes/packets
  still claimed, acquired, compiled or reported, a depth-only fullscreen source was refused, and a scene packet had no
  fullscreen-side path guard; F6 P2 content releases left pending stream/texture copies publishable, counted entries
  wrong, and a failed republish left the residency key claimed; F7 P2 duplicate shader stages overwrote modules,
  compiler metadata crossed stages/failed compiles, and refused pipelines retried every frame; F8 P2 ring overflow
  remembered one slice and sample counts above 64 passed as one sample; F9 P2 surface capability was tied to the
  creation handle, a dead XCB connection was reused and the present transition was uncounted; F10 P3 pipeline-cache
  writers shared one temp name and an unreadable directory read as `Missing`. All fixed; no public SDK API or ABI
  change; `test_vk` 365 cases / 54 suites (363 pass, 2 environment skips), 18 static gates green.
- `graphics-2026-12-23-review-58-module-contracts-and-lifetime-audit.md` — the fifty-eighth pass, an audit of the
  graphics SDK/private module excluding the Vulkan backend: frame expansion entry alignment (`OrderedPass`),
  publication lifetime across shape changes (names copied, cleared on shape edits), scoped plan external names and
  `(owner, name)` identity docs, device-swap teardown, dropped view chain/area liveness, per-target applied-size
  cache, `FrameContext` truncation, commit-before-mutation for chain resize / background switch, input-router
  terminal and per-button motion routing, small-surface layout, hidden-root/opacity publication predicates, memo
  and local-bounds cache keys, diff `program_description`, same-value setter guards, orthographic near-plane rays,
  transient depth-view application/conflict, and SDK contract/documentation corrections. `test_graphics` 826/826
  cases, no public API/ABI change, 12 static gates green.
- `graphics-2026-12-23-review-59-framework-invariants-scope-and-interval.md` — the fifty-ninth pass, a
  framework-level audit of the graphics SDK/private module (excluding the Vulkan backend): scoped plans validate the
  resulting session shape against surviving transient declarations (`TransientConflict`), `PassChain::commit`
  normalizes duplicate restatement rows last-wins and leaves the engine's route as the one diagnostic home for a
  refused commit, `SceneView::setChain` releases view-scoped rows when replaced by another scope, and `setDevice`
  becomes a frame-interval lifecycle verb (waits for the content half too, refuses the interval's own thread with
  `engine.device.refused_from_frame`). `test_graphics` 832/832 cases, no signature/layout change, 12 static gates
  green.
- `graphics-2026-12-24-review-60-elegance-conventions-clarity-maintainability-extensibility.md` — the sixtieth pass,
  a quality pass over the graphics SDK/src/shaders/tests: `[[nodiscard]]` removed from pure query getters, hand-written
  equality lists defaulted `noexcept` (six SDK values, `Sampler`/`PictureStyle`, internal rows; `ProgramVariant`
  compares `bits()`), `PassChain`/`RenderArea` made non-copyable and the unreachable `PassChain::commit` belt removed,
  `BuiltinPipelineBuilder`'s present/transparent/lighting rows extracted to one helper each, the backend registry's
  virtual factory calls moved outside its lock (with a re-entrant factory case), historical review/audit identifiers
  stripped from comments and shaders, and unused public-header includes removed. `test_graphics` 833/833 cases, no
  public signature/layout change; the missing `self` guard on `RenderEngine::initialize()`/`reportEngineProblem` was
  carried into review 61.
- `graphics-2026-12-24-review-61-lifetime-routes-and-callback-boundaries.md` — the sixty-first pass, completing the
  deferred `self`-guard API batch and consolidating lifetime/callback design: `RenderEngine::initialize`,
  `reportEngineProblem`, `releaseContent` and `createArea` keep the caller's handle for the call; plan/take-back
  effects (`PendingEffects`) report and release backend state after the phase gate is released; `Diagnostics` holds
  one shared state and `RenderDevice` walks a lock-guarded route snapshot (ABI 41u); `~RenderEngine` silences its
  sink and detaches its route before teardown; `SurfaceLedger` reads the area's single size and `applyStateDefaults`
  delegates to `resolveRenderState`; `SceneView` null-scene rebind and `CameraManipulator::setScene` hook; callback
  snapshots in `ResizeParticipant`/`PassChain` and per-cause `RenderArea` episodes. `test_graphics` 843/843 cases,
  `test_vk` 367/369 (2 environment skips), `VN_RENDER_BACKEND_ABI_VERSION` 41u.
- `graphics-2026-12-28-review-62-large-model-sorting-and-extraction.md` — the sixty-second pass, on large-model
  rendering cost without new state: `sortCollected` applies its permutation in place with no second `DrawItem` vector,
  and B-rep face chunk extraction reuses one scratch block/incident buffer per task and the planning pass's face bounds
  instead of allocating four vectors per face and rescanning bounds. A steady-publication skip was considered and
  rejected because it would need a process-wide change clock or a duplicated per-row dependency index; the row scan
  stays the one simple source of truth. `test_graphics` 901/901, `test_brep` 44/46 (2 skips), `test_vk` 369/371
  (2 environment skips), no public SDK/ABI/core change.
- `graphics-2026-12-28-review-63-brep-display-and-pick-path.md` — the sixty-third pass, on the B-rep display and pick
  path: occurrence/body clicks resolve the nearest visible face or edge placement (Edge mode and silhouettes stay
  pickable), triangle picks bounds-gate lazy draw trees and reuse cached local bounds, assembly occurrence highlight
  covers descendant placements, and edge extraction pools points per task instead of allocating a vector per edge.
  `test_graphics` 902/902, `test_brep` 44/46 (2 skips), `test_brepstudio` 22/22, `test_gui` 731/733 (2 environment
  skips), `test_vk` 369/371 (2 environment skips), no public SDK/ABI/core change.
- `graphics-2026-12-28-review-64-vk-backend-large-brep.md` — the sixty-fourth pass, on the vk backend at large
  B-rep/assembly scale: `FrameAdmissions` replaces its linear geometry memo and borrow dedupe with reusable epoch
  open-addressing indexes (probe totals exposed as its `Numbers` witness), and `FrameScratch` splits the constant
  ring into a per-DrawItem draw slice (material+draw) and a per-DrawPacket packet slice (lights+shadow) so packet
  constants are written once and shared by its commands; `test_vk` 371/373 (2 environment skips), no public
  SDK/ABI/core change, remaining per-material and memory-pool costs recorded as backlog `T124` / `T125` (both landed
  in the 2026-12-28 follow-up; `memory/graphics.md` records the shared material slice and free-run-indexed pool).
- `graphics-2026-12-28-review-65-brepstudio-display-reconciliation.md` — the sixty-fifth pass, on the BrepStudio
  open/first-edit/display path: additive `TessellationCache::retain()` seeds the document cache from the installed
  projection so the first edit hits unchanged bodies, `BrepScene` reconciles unchanged node groups and placement
  leaves across a revision instead of rebuilding the scene, and `BrepDisplayMap` materializes per-body/kind range
  tables lazily on first query (with placement/owner indexes built eagerly); `test_brepstudio` 23/23, `test_graphics`
  907/907, targeted B-rep `test_gui` 50/50; no graphics SDK/framework ABI change, remaining retain-copy and cache
  capacity costs recorded in `backlog/brep.md` items 3-4.
- `graphics-2026-12-28-review-66-brepstudio-reconciliation-hardening.md` — the sixty-sixth pass, hardening the
  review-65 BrepStudio reconciliation: one-kind projections reconcile instead of falling back every edit, changed-node
  reuse is indexed O(old + new) and material binding scans are skipped when no source material changes, incremental
  conversion preserves per-partition converted material identity, `TessellationCache::retain()` validates mesh kinds
  and span ranges, copies only the newest capacity-fitting records and moves data into the cache, and
  `BrepDocument::recount()` aggregates per part instead of rescanning every occurrence; `test_brepstudio` 24/24,
  `test_brep` 44/46 (2 environment skips), targeted B-rep `test_gui` 52/52, `test_graphics` 907/907; no graphics
  SDK/framework ABI change, remaining retain-copy/capacity costs stay in `backlog/brep.md` items 3-4.
- `graphics-2026-12-29-review-67-brepstudio-structure.md` — the sixty-seventh pass, a structure/maintainability cleanup
  after the BrepStudio display reconciliation: per-kind `BrepScenePartition` (declaration header plus a compiled
  implementation shared by the plugin and `test_gui`) owns the face/edge node tables, retained leaf rows, root and
  base material, and `BrepScene` keeps only root state wrapping, structure matching, display mode and the display
  map; `BrepDisplayMap` uses optional lazy kind tables, a single resolved owner context and one displayed-kind
  predicate; `BrepRenderView` extracts scene clearing/installation/selection/visibility/picking helpers;
  `BrepDocument` shares its snapshot-restore and empty-source refinement paths; `TessellationCache::retain()` factors
  its validation into small helpers; a changed entry with a source material no retained leaf holds is converted by
  the synthetic build instead of being discarded. Witnesses: `test_brepstudio` 24/24, `test_brep` 44/46 (2 environment
  skips), targeted B-rep `test_gui` 53/53, `test_graphics` 907/907; no public SDK/ABI change.
- `graphics-2026-12-29-review-68-vk-backend-memo-batches-lifetime.md` — the sixty-eighth pass, auditing `gfx_backend_vk`
  program/pipeline memo identity, refused-upload memory, upload batch lifetime, failed-frame rewind and full-screen
  recipe resolution: the pipeline memo key now carries the vertex layout, a refused compile keeps its sentence and a
  stage-missing pipeline refusal is remembered, full-screen programs/pipelines use the per-head memo, upload batch
  books survive across frames and are dropped by destroying the `ContentBatchHandle`, refused texture uploads are remembered per
  revision (T71 closed), and failed-frame rewind restores moved-layout history before resetting own targets;
  `test_vk` 388/386 with 2 environment skips, no public SDK/ABI change.
- `graphics-2026-12-29-review-69-vk-backend-refusals-layout-target-release.md` — the sixty-ninth pass, on `gfx_backend_vk`
  refusal retention and ownership boundaries: refused geometry builds keep their sentence and are a per-head memo,
  one `fillVertexLayout` recipe feeds both the frame-head pipeline key and the persistent pipeline key, a refused
  full-screen recipe uploads no stand-ins or imported textures, and an unparked `TargetTable::release` destroys its
  record instead of leaking its images and slices; `test_vk` 391/389 with 2 environment skips, no public SDK/ABI
  change.
- `graphics-2026-12-29-review-70-vk-backend-keys-resolve-and-window-edges.md` — the seventieth pass, on `gfx_backend_vk`
  key completeness and failure-boundary correctness: the per-head pipeline memo keys target compatibility by value, the
  full-screen source picture set bounds import uploads and stand-ins, the cache file replaces atomically without
  delete-first fallback, descriptor-set keys include image layouts and the uniform ring, resolve `DontCare` is per
  attachment, borrowed drivers get their own timestamp pool, target build/resize failures are `ReportOnce` episodes,
  Probe bring-up fails on a surface/attach refusal, a lent target cannot rebuild without its own depth picture, and
  contract docs match implementation; `test_vk` 402/400 with 2 environment skips, no public SDK/ABI change.
  `gfx_backend_vk` plus companion large-scene B-rep scaling: one device queue service owning synchronization,
  submission sequence/proof and per-operation presentation outcomes while `DeviceCore` keeps the session's one loss
  recorder, leased platform connections/surfaces and typed presentation state with an explicit rebuild state, one
  guarded immutable `DeviceFacts` value whose derived `Capabilities` feeds enforcement, a frame transaction/workspace
  clock with cause-indexed episodes owned by their units, column-owned target attachments and pure validation with
  reverse borrow-edge checks, canonical cache recipe keys with complete vertex input state and device-scoped resource
  generation tokens, separated program/pipeline stores with a shared dynamic-state contract, one content upload-batch
  owner with a borrowing RAII driver batch handle and refused/unproven staging quarantine, stream arena slices with
  direct-write preservation and batched multi-block barriers, source-lease-validated shared geometry recipes and frame
  geometry plans, shared derived bounds/lazy placement-metric triangle+segment BVHs and base-material highlight
  bindings, and once-per-face B-rep tessellation/stable-key cache/direct-fill scaling with measured chunk budgets;
  migration waves and all audit passes folded in; no public SDK/ABI or value-layout change.
- `graphics-2026-12-30-review-74-vk-backend-frame-ownership-and-boundaries.md` — the seventy-fourth pass, on
  `gfx_backend_vk` frame-transaction ownership and boundary truth: `FrameRun` settles the upload batch exactly once
  (`ContentCaches::abandonFrame` removed), failed completion-fence acquisition reports `vk.frame.fence_failed` and
  performs the full rewind/give-back/refusal cleanup (`Device::refuseNextCompletionFence()` test door), full-screen
  source eligibility is one `FullscreenSource` predicate shared by head and recorder (no stand-ins/imports for refusing
  sources, over-wide cause checked before missing stand-in), session start re-arms all episodes and clears claim
  conflicts, `FrameHead::storageGrows()` counts only capacity-short growth, swapchain failure/empty extent, lost-device
  initialize, pipeline/sampler/memory/readback allocation and `noexcept` truthfulness were fixed; `test_vk` 422 cases
  (421 pass, 1 environment skip), no public SDK/ABI change.
- `graphics-2026-12-30-review-75-vk-backend-main-body-and-structure.md` — the seventy-fifth pass, on `gfx_backend_vk`
  main-body ownership and structure: retained units copy immutable `DeviceFacts` values instead of borrowing raw
  pointers, `WindowTarget` removes its duplicate `detached` mirror while keeping the explicit device-binding bit,
  unreachable `ContentUploadBatches::abandon` and dead device-debug state are removed, `FrameHead::frameSerial` opens
  only in `beginFrame`, `FrameDriver::prepareFrame` arms upload settlement only after its command buffer opens, and
  false `noexcept` declarations were removed from allocating timeline/queue/readback/image/target/window helpers;
  `test_vk` 426 cases (424 pass, 2 environment skips) and ASan `test_vk` 424 pass / 2 environment skips with no finding,
  no public SDK/ABI change.
- `graphics-2026-12-30-large-geometry-scaling-design.md` — implemented (S1–S4) design record for scaling scenes and
  `gfx_backend_vk` to 500k geometries: compact chunk-shared scene rows with immutable content tables and change-driven
  publication clocks (split selection/content revisions), a backend-neutral `DrawBatchList` separating recipe facts from
  compact per-draw records with an explicit order contract, and a capability-gated vk batch content ABI (`VineBatchView`
  push constants + `VineDrawRecords` storage buffer) with per-recipe planning, run splitting, staged draw-data buffers,
  dense geometry admission and one indirect draw per run, while the legacy `DrawItem`/host-program path stays the
  fallback; normative facts live in the graphics design pages and `vk-backend.md` §2.35 / F16. The review hardening
  removed the unused owned-frame mirror, reused/compacted content slots, made the change feed a flat watched-buffer
  dependency table, added the pre-grouped depth-policy refusal and batch-compile legacy fallback, and split batch records
  into aligned dynamic-offset storage chunks so a frame past `maxStorageBufferRange` still draws.
- `async-2026-11-27-review-1.md` — the first async pass: **what `Destroy` assumes, who owns a completion, and which thread
  the continuation runs on** (the 28 headers read line by line against the design page's contracts; the suite read by its
  index; three standalone ASan probes outside the tree are the evidence the suite does not carry). Six findings -
  `CancelPolicy::Destroy` destroys a child that is not suspended on a withdrawable awaiter: the default
  `withTimeout(runOn(pool, f), d)` frees the frame from the timer thread while `f` still runs on the worker (measured:
  heap-use-after-free), a pool hop is the one awaiter that publishes its handle and cannot withdraw it (measured:
  the worker resumes a freed frame), and `StopAndWait` cannot bound a callable, so neither policy bounds pool work;
  `resumeWaitersOneByOne` loops on a reference to the `TaskCompletionSource`'s own member, so a waiter that closes its
  source inside the resume is a use-after-free (measured), with the latch and the condition variable of the same shape;
  the timer thread runs the caller's continuation after every sleep, cancelled composition and queue hand-off (measured),
  so thread affinity changes silently and one long continuation delays every timer in the process; `whenAny` on an empty
  list returns for the void overload and throws for the typed one (measured); `retry` retries cancellation and takes no
  token; four small rows. Lists what was checked and cleared. Adds no backlog entry; §6 lists the order. §8 (2026-11-28)
  is the gcc 16 / Linux re-run of the same probes: every memory-safety finding reproduces on the same source lines, six
  evidence items are corrected there (the suite reads 182 of 183 here, the recorded stack-depth case), and the semaphore
  and the reader-writer lock join Q2's scope. §9 records the redesign round that followed the same day: `runOn` parks on a
  `TaskCompletionSource` instead of hopping (design 2.10), a hop is a claim its awaiter withdraws, the completion loops hold
  their state, both `whenAny` spellings refuse an empty list, `retry` stops retrying a cancellation, and the registration-failure
  plumbing is deleted with its false premise.
- `async-2026-12-15-review-2.md` — the second async pass, after the 2026-11-28 redesign: **naming semantics and the defects
  the 189-case suite does not reach** (all 27 headers, 7,943 lines, read against the design page, memory, backlog, review 1
  and the naming commits `6c4079b5` / `b736a86c`; Debug suite rebuilt and run 189/189). Ten findings - `When.hpp` frees a
  sibling still inside `final_suspend::await_suspend` under `Destroy` (the `in_await_suspend` flag guards only the waking
  child and is a racy plain `bool`), and three non-template free functions in `When.hpp` lack `inline`, so a second TU
  including it fails to link (measured LNK2005); `withTimeout(..., StopAndWait)` waits the full timeout after the wrapped task
  already finished (measured 406 ms of a 400 ms timer) because the internal timer ignores the environment token;
  `ScheduleAwaiter` writes `claim_` after `enqueue`; a failed `runShared` spawn poisons a `SharedTask`'s `started` flag; a
  closed `AsyncQueue` answers with `logic_error` on push and `runtime_error` on pop; `timeoutTask<T>` emits MSVC C4033;
  `Scope::detach()`'s doc contradicts its implementation; plus `Scope` lock coverage, a stale `notify_all` paragraph and a
  dead void branch. Ten naming/semantics rows (`CancelPolicy::Destroy` means "abandon wait" in `Scope::join`,
  `SharedTask::result()` vs `Task::result()`, `WakePeerAndContinue` not named `*Awaiter`, `owns_lock` outside the snake_case
  exception, awaitable shape and guard API splits, `whenAll`/`whenAny` argument order, forwarding wrappers adding frames,
  `requestAbort` vs `cancel`, ...) and four record drifts (header count, the stale known-red memory note, pre-rename names in
  bug docs and one test comment). Lists what was checked and cleared and a suggested order; changes no code. §8 (second pass,
  appended) adds the lazy member-coroutine use-after-free (`TaskCompletionSource::task()` and `AsyncLatch::wait()` measured
  with ASan: the body reads `this->state_` on first resume, so destroying the object before awaiting the task is a UAF, and
  the same shape sits in the CV wait, queue push/pop and `Scope::join`), `Scope::join` with an already-stopped token under
  `StopAndWait` (measured: throws in 0 ms, child never asked to stop), `/W4` shadow warning and header hygiene rows, three
  documentation contradictions, two naming rows (`withCancellation` vs `withStopToken`; the member-coroutine lifetime rule),
  a test-suite audit (S1 `runBoundedly` detaches a thread holding stack references; S2 timing-based races; S3 public API
  with zero test references) and one more rename drift.
- `async-2026-12-23-review-3.md` — the third async pass, after the 2026-12-16/17 structure and naming passes: five
  state-lifetime findings fixed with tests where reproducible. A `Scope` batch's first failure was erased by the next
  `spawn()` when the child finished before `join()` (`outcome_reported` now keeps it until joined); `SharedTask` cached its
  result through optional move assignment, adding an undocumented move-assignment requirement (`emplace` now needs only
  move construction); a throwing `AsyncQueue::pop()` move after `pop_front()` skipped the `WakePeerAwaiter` hand-off and
  stranded a bounded producer (the return slot is built before the pop, and `pop_front()` runs only on success); the
  blocking drive's stack `WaitEvent` could end while `binary_semaphore::release()` still used it (now shared-owned by
  `driveBlocking()` and `WaitTask`); and `TimerService` destroyed a posted wake's owner under the timer mutex (reset
  outside it). Debug 211/211, ASan/TSan 210/210 excluding a pre-existing Clang 23 coroutine-parameter cleanup report on
  the unmodified `AThrowingMoveFailsThePushInsteadOfTerminating` probe; new cases pass under both sanitizers.
- `async-2026-12-23-review-4.md` — the fourth async pass, a structure/naming/main-body follow-up: a move-only
  `TaskCompletionSource` result is consumed once under the state lock, the slot is cleared and a second consumer throws
  `std::logic_error` (the old path silently yielded a moved-from value); `TaskCompletionSource`, `AsyncQueue` and
  `withCancellation` constrain their value boundaries (`StorableValue`/`ProducedValue`); composition detail names
  `WhenBaton`/`WhenCancelCallback` become `CompositionBaton`/`CompositionCancelCallback`, and the blocking finalizer
  local is `wait_event` (no Clang `-Wshadow`); `completeWithValue`, `QueuePushAwaiter` and the `SharedTask` cache path
  drop one move each; §2.13's `complete*` helper wording is corrected. Debug 212/212, `test_asyncqt` 2/2, ASan/TSan
  211/211 excluding the same pre-existing report, no public API/ABI change.
- `async-2026-12-24-review-5.md` — the fifth async pass, a boundary/exception-spec/contract follow-up:
  `StorableValue` now requires `std::move_constructible` for non-void values, so an immovable result is rejected at
  every value-bearing template boundary instead of failing in `std::optional::emplace`; `AsyncConditionVariable()` is
  no longer `noexcept` (its shared state is `std::make_shared`, so allocation failure throws instead of terminating);
  `resumeOn()` regains `[[nodiscard]]`; `withTimeout` states its task must be non-empty, `runToCompletion` states
  `pump()` must not throw, `TaskCompletionSource::setException(exception_ptr)` states the null rejection,
  `SharedTask::isCompleted()` qualifies `value()` as non-void, `WaiterQueue::forEach` has conditional `noexcept`, and
  backlog A5 records `TimerService`'s allocation exposure. Debug 212/212, `test_asyncqt` 2/2, ASan/TSan 211/211
  excluding the same pre-existing report, no public API shape/ABI change (the concept narrows to already-required
  movable values; the constructor's `noexcept` is widened only).
- `async-2026-12-24-review-6.md` — the sixth async pass, a structure/naming follow-up: all intrusive waiters and the
  resume claim use `handle_` for their coroutine handle; `TaskCompletionSourceBase`'s state member is `state_` instead
  of `impl_`; `ThreadPoolScheduler` holds its pool by reference; lock-required helpers are `dequeueReaderLocked` and
  `takeFromLocked`; `detail::WaitTask` hides `handle_` behind `start()`/`promise()`; `HandOff` constructor parameters
  drop field-style underscores; `Task` and `Generator` collapse repeated `public:` blocks; `withTimeout`'s no-option
  doc matches the default `Destroy` policy. Debug 212/212, `test_asyncqt` 2/2, ASan/TSan 211/211 excluding the same
  pre-existing report, no public API/ABI or behavior change.
- `async-2026-12-24-review-7.md` — the seventh async pass, a public naming/concept alignment evaluation and change:
  `CancelPolicy` becomes `CompositionPolicy` (composition child disposition, paired with `CompositionOptions`);
  `AnyTask` is removed in favor of `std::vector<Task<void>>` (`detail::toAnyTasks` -> `detail::toVoidTasks`);
  `AsyncLatch::isReady()` becomes `try_wait()` to mirror `std::latch`; `AsyncReaderWriterLock`'s private try helpers
  use `tryAcquireRead`/`tryAcquireWrite` and their `Locked` forms; `resumeOn`/`scheduleOn` and the cancel/stop
  vocabulary are documented against cppcoro/P2300/P3149 rather than renamed. `Task::result()` is deliberately
  unchanged. No behavior or layout change; Debug 212/212, `test_asyncqt` 2/2, ASan/TSan 211/211 excluding the same
  pre-existing report.
- `appfw-progress-2026-12-06-review.md` — the progress round, on the bar's host vs the operation's host, the
  foreground slot and the background role, and the meshstudio consumer. One P0: a `LongRunning` command admitted as
  a background task takes the foreground host from `ProgressHost::current()`, resets its indicator and overwrites its
  label while its own host never receives progress (`open_mesh` beside `simplify` is the reachable trigger); landed
  as `CommandExecutionContext::progress()` returning the narrow `OperationProgress` surface (plugin ABI 21u) plus a
  background-progress witness. Five P1s: `current()`
  documented as the operation's own entry point, the `executeChild` bar claim, the cancel wording vs the chain
  cancellation unit, the snapshot conveniences routed through `currentView()` and sampling a host twice, and "task" =
  host vs chain (badge counts hosts, the list has no chain identity). Seven P2s: borrowed-pointer views with no
  consumer, `isActive` naming, `scope()` label-before-reset, the dead `ProgressScope::name`, per-percent row rewrite,
  the product's mixed `LongRunning` classification, and the two cancel affordances. Records the batch plan
  (`B1`-`B3`) and the four questions (`Q1`-`Q4`) to settle before fixing. The admission side then took accurate names
  (`CommandAvailabilityContext`, `admission()`, `documentTypeId()`; plugin ABI 22u) and now returns the exact value the
  gate evaluated. §9 lands the no-ABI batch (F5 single sample, F9 stage transition, F11 row rewrite, F4/F13 cancel
  wording, F8 `hasActiveHosts()`) and records the correction to F7/F10: the stage's introspection accessors and the
  borrowed identity views are framework vocabulary and stay; the inert scope's zero answers were the defect.
- `meshstudio-2026-12-14-review-1.md` — the product's first review pass, on the framework and concept layer: the
  three-way split, the operation abstraction, the progress/cancellation seam, the document model, selection identity
  and the edit/undo story (draft, non-authoritative; tree `fcfdc9ca`).
- `meshstudio-2026-12-14-review-2-function-and-architecture.md` — the second pass, on the user-facing function
  surface and the architecture behind it (draft, non-authoritative; tree `fcfdc9ca`).
- `meshstudio-2026-12-14-review-3-algorithms.md` — the third pass, on the five `meshstudio::Kit` algorithms, their
  contracts and the numbers they produce (draft, non-authoritative; tree `fcfdc9ca`).

## backlog/ — open work

Only items that are **not done and have a trigger**; delete them when done, and delete them when the
decision is not to do them (the reason goes into an ADR).

- `graphics.md` — graphics / vsg open items (content, backend resources, platforms, object model).
- `appfw-startup.md` — what is left of the startup flow (the Windows half).
- `appfw-command-manager.md` — CommandManager open items (per-target serialization, a task queue, a `Background` command flag, a distinct busy refusal reason).
- `appfw-close-and-quit.md` — close/quit open items (a command that closes its own target, the refusal reason reaching the initiator, a window close gate, naming the blocking command, the abandonment warning as a test).
- `appfw-progress.md` — progress presenter open items (finished-task history, the badge locating its row, elapsed time, console cancel for a background task).
- `appfw-cli.md` — CLI open items (external subcommands, core/gui split, config file lock, output controls, shell completion, a hard load-time host requirement, capability-id mirror, document categories, plugin install domain, an automated `--open` case, Qt-free render seam, host-stage product actions, boolean/switch parameter kind).
- `appfw-ribbon.md` — Ribbon open items (order, item id, custom layouts, contextual tabs, manifest, per-window state, one shell catalogue list, withdrawing the shell's tabs on unload).
- `appfw-status-bar.md` — status bar open items (persisted user show/hide and reorder, an overflow drawer/grouping for many right-side tools, command-backed toggle items, terminal/pinned edge policy).
- `appfw-selection.md` — selection open items (selection-domain command/CLI entry, a persisted preferred selection domain).
- `appfw-plugins.md` — plugin-system open items (plugin classes in the framework namespace, a per-plugin library directory, install-time file copying, the product id agreed by build and app).
- `appfw-command-arguments.md` — what is left of command arguments (a text pipeline, object arguments, the form on `InputBox`; the shared result renderer landed in 2.25).
- `appfw-eventbus.md` — EventBus open items (the O(N²) drain on a large pending set, and the enum width that belongs to the next plugin-ABI batch).
- `appfw-app-info.md` — app-info open items (build-time version, manifest and third-party acknowledgements).
- `appfw-translation.md` — translation open items (runtime switching, the first English catalogue, plugin metadata, the lupdate gate, the deployment rule for the override file).
- `async.md` — async's next steps (cancellation environment, scope, the go/no-go on frame allocation, a generator of move-only values, a duration parameter that takes any period).
- `base-core.md` — base/core open items (currently empty).
- `base-crash.md` — crash-report open items (last-crash prompt, terminate, stack guarantees, read-only directories, Linux, the upload trigger).
- `base-progress.md` — progress open items (stale-stage detection, the `max <= 0` policy, a non-throwing callback, the appfw plugin-ABI coupling).
- `base-runtime.md` — persistent cache backends (file/database) when a consumer appears, real plugin unload, and Windows identity coverage.
- `base-system.md` — the missing design page for a platform-seam module, the fixed-width value types its SDK predates, and the macOS enumeration gaps.
- `brep.md` — runtime B-rep open items (OCCT backend verification, booleans and sewing).
- `brepstudio.md` — BrepStudio open items (per-instance part-definition override, boolean/body merge edits, XCAF colors/materials/visibility, 3D box selection and hover preselection, replace face by a named surface/body).
- `crypto.md` — crypto open items (error-code classification, Argon2 threading mode, configurable write-out scheme, a second AEAD, leak detection).
- `geom-planar.md` — planar-geometry open items (ellipse / arc / the `ConicCurve` layer, planar queries, `CircleCurve::pointAt`).
- `geometry.md` — spatial-geometry open items (solid intersection, triangle-face types, fourth derivative and offset order, table algorithms and temporary allocation in spline evaluation, the missing intersection pairings).
- `loaders.md` — loaders open items (ownership and entry point for point-cloud I/O).
- `meshstudio.md` — Mesh Studio open items (a GUI parameter form, edge-collapse simplification, save/undo, a
  flow composed of child commands, derived adjacency, welding/compaction, importing another document, and stable
  element ids).
- `robotstudio.md` — Robot Studio open items (device-definition editing, gizmo/multi-selection, undo, IK-by-drag,
  collision display, a rigid-object role, incremental scene updates, and the batch front end that would reopen the
  one-executable decision).
- `robotics-kinematics.md` — robotics kinematics open items (other concurrent-axis triples, parallel triples,
  general 6R analytic coverage and solver diagnostics).
- `windowing.md` — windowing open items (the input a created window has not learned to report).
## memory/ — module notes

- `glossary.md` — **one spelling per concept**: the English code spelling ↔ the words the Chinese pages use, the retired spellings and the false friends; prose always uses the code spelling.
- `graphics.md` — graphics / vsg live facts: mechanisms, criteria, traps and "why it was decided this way at the time".
- `core.md` — core facts: a type descriptor registers only through `Type::obtain()`, the two declaration forms (inline and out-of-line), and the export convention for interfaces.
- `crypto.md` — crypto facts: backend initialisation in one place, wolfSSL's `Md5`/`Sha256` macros colliding with `::Hmac`, incremental GCM buffering, test vectors and the commands.
- `geometry.md` — geometry facts: the SDK class export convention and the five primitives' local space.
- `appfw.md` — appfw cross-cutting rules (threading / no user code under a lock / lifetime).
- `async.md` — `src/base/async` facts.
- `base-runtime.md` — loader identity and retention, the typed cache seam and its outcomes, the detached process-lifetime sweeper, and the overwrite rule.
- `base-system.md` — `base/system` facts: one platform per file behind `SystemPlatform.hpp`, the CMake `HEADER_FILE_ONLY` rule, the sysfs / windows.h traps, and the per-platform contracts.
- `imaging.md` — imaging facts.
- `imageio.md` — imageio facts.
- `loaders.md` — the loaders layer index.
- `robotics-kinematics.md` — Robotics kinematics facts.
- `robotics-proximity.md` — Robotics proximity facts.

## bugs/ — bug records

Symptom / root cause / status / files involved / verification, one file per bug; a fixed record keeps
its history marker, an unfixed one states its status.

- `vsg-embedded-init-crash.md`
- `vsg-content-address-recycled-before-rows.md`
- `spline-knotspan-hang.md` — `geom::detail::knotSpan()` made no progress on the "last two spans" bracket, so evaluating a B-spline with internal knots hung.
- `vsg-embedded-blank-render.md`
- `vsg-resize-distortion.md`
- `vsg-maximize-black-band.md`
- `shared-task-batch-resume-uaf.md`
- `base-runtime-sweeper-static-terminate.md` — the cache's sweeper was a joinable static `std::thread`, so a started cache with static storage duration aborted the process at exit; the state is now immortal and the worker detached.
- `docking-flyout-under-render.md`
- `docking-layout-transitions.md`
- `docking-tab-dangling-client.md`
- `docking-title-click-hides-pane.md`
- `model-viewer-fit-not-framing.md`
- `async-scope-reuse-after-stop.md`
- `async-runon-move-only-arguments.md`
- `async-queue-reentrant-pop-uaf.md`
- `async-cv-wait-cancel-lock.md`
- `async-tcs-multiple-value-consumers.md`
- `async-tcs-move-only-silent-moved-from.md`
- `async-queue-nondefault-values.md`
- `async-withcancellation-token-propagation.md`
- `async-queue-noexcept-failures.md`
- `async-scope-unjoined-failure-lost.md`
- `async-shared-task-nonassignable-value.md`
- `async-queue-pop-throw-strands-producer.md`
- `async-blocking-drive-event-lifetime.md`
- `async-timer-posted-owner-under-lock.md`
- `async-condition-variable-noexcept-constructor.md`
- `appfw-commandmanager-shutdown-drain-timeout.md`
- `appfw-commandmanager-exclusive-admission-race.md`
- `appfw-commandmanager-admission-exception-safety.md`
- `appfw-commandmanager-current-command-pointer-lifetime.md`
- `appfw-commandmanager-async-instance-lifetime.md`
- `appfw-commandmanager-disabled-preference-lost-update.md`
- `appfw-userio-destructor-pending-read.md`
- `appfw-progress-host-pointer-across-threads.md`
- `appfw-console-progress-reporter-sink-under-lock.md`
- `appfw-console-answer-in-history.md` — the console recorded every submitted line, so an answer to a prompt (a file path, a number) came back through Up as a command, and a matching prefix let completion rewrite the answer into a command name; `beginInput()` / `endInput()` now bound an explicit answering mode that history, completion and the accent all follow.
- `appfw-console-completion-refresh-off-thread.md` — `commandsChanged` fires on the thread that changed the command set, and the console's handler read the bound panel and the plugin display names there before marshalling only the final write; the handler now posts, carrying a liveness token.
- `appfw-console-rebind-leaves-read-waiting.md` — changing (or clearing) the bound console panel left a waiting read parked on a prompt drawn on the old panel; the binding change now releases it.
- `appfw-directory-list-validated-as-files.md` — a directory list converted its options to the file type and validated each entry as a file, so `askDirectoriesAsync()` accepted files and refused directories; both list overloads now go through one `PathRule` carrying the directory flag.
- `appfw-posted-message-outlives-application.md` — `reportToUser()` posted a borrowed `UserIO*`; the queued call now asks `Application::current()`, which is cleared before the I/O is released.
- `vsg-depth-bias-not-declared-dynamic.md`
- `graphics-renderengine-addpass-null-pass-crash.md`
- `graphics-default-content-registry-outlived-by-statics.md` — the default `ContentRegistry` was a function-local static,
  so it was destroyed before the file-scope caches whose destructors release content handles (`AxesMarker`'s prototype
  vector): a SEGV inside `release()` during `__cxa_finalize`, found by the full-suite TSan run. The registry is immortal
  now, which is what its header had always promised.
- `graphics-scene-memo-key-missing-view-basis.md`
- `graphics-transparent-sort-uses-origin.md`
- `graphics-msaa-picture-store-between-passes.md` — every pass that resolves into a picture stored the multisampled sample buffers `DontCare`, and the next pass into the same target loaded them (the forward MSAA recipe draws main / background / transparent into one picture); fixed: the frame's last writer is the one that resolves, and a later frame's load is backlog `T89`.
- `graphics-transient-one-name-two-shapes.md` — a transient table keyed by identity alone replaced and released the first pass' target when a second pass declared the same name with another shape; fixed: the plan refuses it (`transient-conflict`).
- `graphics-transient-extent-in-logical-pixels.md` — a transient with no extent was built from the frame's logical size while `Target::extent` is device pixels, so a HiDPI transient was half size; fixed: `EngineFrame::deviceSize` is the one conversion.
- `graphics-passchain-restate-before-apply.md` — `restate` wrote the row before `apply()`, so a refused commit left the chain stating a shape the engine did not hold; fixed: the candidate shape is committed before the row is written.
- `graphics-light-overflow-unreported.md` — four draw sites discarded `packLightBlock`'s count and nothing produced `ChannelIgnored`, although the header and the design page promise one report per episode; fixed 2026-12-03 (`R41-2`): the recorder answers `LightCounts` and the device reports `vk.content.lights_ignored` once per driver episode.
- `graphics-deferred-background-two-owners.md` — the deferred lighting program wrote a literal background colour while the forward path used the pass' clear, so one scene had two backgrounds and a host's clear was ignored on one path; fixed 2026-12-03 (`R41-2`): the program discards background pixels and the lighting pass states the clear it owns.
- `graphics-shadow-cone-clamped-to-85.md` — the shadow camera clamped a spot cone to 85° while `Light` accepts 90°, so a wide spot lit a ring it could never shadow; fixed 2026-12-03 (`R41-2`): `kMaxSpotConeDegrees` is the one ceiling both the light's clamp and the fit read.
- `graphics-collection-memo-viewport-undeclared.md` — a viewport-less collection with auto-scaled billboards was cached as viewport-insensitive, so a later view with a viewport reused billboards at their authored scale; fixed 2026-12-03 (`R41-2`): the memo keys on the placement's `declaredDependence()`.
- `graphics-sdk-comments-name-removed-setters.md` — SDK comments named `RenderPass::setDesc` / `setDepthView` / `setProgramOverride` / `setPolygonModeOverride` / `presented_snapshot` after the property spelling replaced them, and one stated the pre-graph ascending-order scheduler; fixed 2026-12-03 (review 41 V9: `scripts/check_header_symbols.py` resolves every `Class::member` a public header names, and `check_doc_symbols.py` rule 4 does the same for the two living guides).
- `appfw-parameter-form-outlives-the-window.md` — the modeless parameter form was a parentless top-level dialog, so it was a PRIMARY window: closing the main window left the form on screen and `quitOnLastWindowClosed` never fired. Fixed 2026-12-10: the form is an owned window of `MainWindow::current()`, every form clears `WA_QuitOnClose`, and the collector releases the wrapper only while its widget is alive.
- `appfw-console-result-reads-dead-coroutine-closure.md` — the console started a command in an immediately invoked capturing coroutine lambda, so its output declaration lived in the closure temporary destroyed while the run was suspended on the parameter form; on resume the result was rendered against a dead vector (declared outputs lost, or the UI hung in `commandResultText()` once the dialog's event loop had overwritten the stack). Fixed 2026-12-21: the dispatch is the named coroutine `reportCommandResult()` with the declaration as a parameter, in the coroutine frame.
- `base-brief-tag-duplicated-by-conversion.md` — the 2026-12-02 comment conversion prepended `@brief` to blocks that already carried it, leaving 356 `@brief @brief` occurrences in 87 files; fixed 2026-12-03 (review 41 V10: `scripts/check_comment_blocks.py` holds one `@brief` per block and requires it to open the block).
- `graphics-layout-step-runs-in-view-destruction.md` — a layout step ran from `~SceneView` and called `RenderControl::view()` on a control whose `Impl` was already destroyed; steps are now dropped first and run only from a geometry event.
- `demo-chain-never-adopted.md` — the demo built a `PassChain` and never adopted it with `setChain`: the transparent scene the chain owns was never published (sky/overlay missing) and the chain's size could only be fixed up by the demo itself; after the fix the view maintains it in one place.
- `vk-screen-draw-inherits-pass-depth.md` — vk's full-screen draw inherited the pass's `TestAndWrite` depth policy, so against a target with depth / borrowed depth the whole full-screen pass was discarded (the window and the deferred composite went black with zero VUIDs); a full-screen packet now always uses `Disabled`, with a regression case.
- `vk-screen-pass-shaded-without-the-map.md` — vk's full-screen set always bound the shadow white stand-in / zero block, so a deferred lighting program never saw the real shadow map (forward had shadows, deferred did not, with zero diagnostics); the screen path now uses the pass-resolved `ShadowSource`, with a regression case.
- `demo-preview-passes-shared-one-name.md` — the demo's four G-buffer previews shared the single name `gbuffer_preview`, and the plan matched rows by `(owner, name)`, so only the last one survived; a layout reshuffle then changed the objects without re-declaring them, so the rectangles never took effect. Fixed as one preview per name plus a re-declaration on the layout step.
- `vsg-teardown-frees-in-flight-resources.md` — the vsg backend freed resources still being read by a submission at teardown / frame-graph replacement (the source of the heap corruption); includes the valgrind evidence, the two fixed sites and the remaining prepare-only path.
- `vk-target-fresh-data-race.md` — vk's readback "no-wait refusal check" read the target record's fields outside any lock, racing the frame body's write of `fresh` (one TSan report); the record became a value snapshot taken under the table lock (`TargetTable::peek`) plus an atomic `fresh`, and the phase-two and frame-body read sites became atomic loads.
- `kinematics-prismatic-fk-nonidentity-quaternion.md`
- `kinematics-solveik-end-frame-transform-dropped.md`
- `kinematics-joint-origin-drops-fixed-transform.md`
- `kinematics-solveik-guess-ignored.md`
- `kinematics-state-qstate-root-ignored.md`
- `kinematics-pieper-joint-type-unvalidated.md`
- `kinematics-iksolver-type-not-recreated.md`
- `kinematics-q-noexcept-allocation.md`
- `kinematics-frame-addchild-cycle.md`
- `kinematics-pieper-joint-limit-wrap-range.md`
- `kinematics-jacobian-zero-seeds-bypass.md`
- `robotics-io-appendwarning-buffer-overrun.md`
- `robotics-io-unit-scaling-not-exported.md`
- `robotics-workcell-addobject-foreign-parent.md`
- `robotics-workcell-reinit-dangles-mounted-children.md`
- `robotics-proximity-addobject-no-rollback.md`
- `robotics-io-workcellexport-duplicate-device-packages.md`
- `robotics-proximity-hascollision-empty-contacts.md`
- `robotics-proximity-unpaired-endupdate-rebuild.md`
- `robotics-io-top-level-parent-frame-ignored.md`
- `kinematics-unbounded-joint-sentinel-disagreement.md`
- `kinematics-solveik-all-solutions-contract.md`
- `kinematics-jacobian-prismatic-step-unit.md`
- `robotics-io-prismatic-limit-unit.md`
- `robotics-workcell-device-setq-partial-write.md`
- `robotics-io-unnamed-mount-frame-export.md`
- `robotics-workcell-init-null-rejected.md` — `MotionDevice::init(nullptr)` / `Scanner::init(nullptr)` threw instead
  of clearing the device because the derived data wrap turned null into an empty definition.
- `robotics-kinematics-getq-subtree-shift.md` — `getQ` advanced by the values read instead of the joint's dof count,
  so a state registering only a subtree shifted later joints into earlier slots.
- `robotics-io-unnamed-object-export.md` — `WorkcellIO` wrote `<obj name="">`, a package its own parser rejects.
- `robotics-io-warnings-never-surfaced.md` — the `ctx.msgs` warning buffer died with the call; warnings now go to
  the framework log.
- `robotics-workcell-joint-type-dof-default.md` — `Joint(FrameType)` seeded revolute zero-axis dofs for prismatic
  and planar frame types.
- `robotics-workcell-reinit-keeps-previous-kind.md` — a re-init with an unkinded definition kept the previous
  definition's `DeviceKind` instead of restoring the subclass default.
- `brepio-first-step-read-zeroed-statics.md` — `stepReadParameters()` read OCCT's `Interface_Static` values before
  any STEP controller had registered them, so a fresh process' first STEP read got zeroed parameters and answered
  `InvalidData` while a retry in the same process worked; the helper now initializes both STEP controllers first.

Note: `memory/` stays terse and fact-shaped; detailed design goes to `design/`; one file per bug.
