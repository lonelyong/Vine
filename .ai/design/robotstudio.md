# Robot Studio — the device and workcell product

> **Status**: draft (batch 1 landed: the boot, `robotstudio::Kit`, the two document types with their openers, `open_device` / `open_scene` / `reload_document`, the Robot tab and the Open Backstage page; batch 2 landed: the document family seam `RobotDocument`/`SceneSource`, the scene walk and the one 3D view registered for both type ids; batch 3 landed: the structure, properties and joint panels, the joint write and the re-pose path; device-definition editing and undo are backlog)
> **Last verified**: 2026-12-06
> **Scope**: the `robotstudio` product — one GUI front end, one content plugin, the product library (`robotstudio::Kit`), the two document types (`device`, `scene`), and the view, panels, ribbon and Backstage pages those documents own. It excludes the robotics core and IO contracts (`robotics-io-design.md`, `robotics-proximity-design.md`), the host contract (`appfw-app-hosts.md`), and the graphics scene vocabulary (`graphics-scene.md`, `graphics-geometry.md`).
> **Sources**: `src/robotics/core/sdk/vine/robotics/workcell/Workcell.hpp`, `src/robotics/core/sdk/vine/robotics/workcell/Device.hpp`, `src/robotics/core/sdk/vine/robotics/workcell/MotionDevice.hpp`, `src/robotics/core/sdk/vine/robotics/workcell/RigidObject.hpp`, `src/robotics/io/sdk/vine/robotics/io/DeviceIO.hpp`, `src/robotics/io/sdk/vine/robotics/io/WorkcellIO.hpp`, `src/viz/graphics/sdk/vine/graphics/SceneBuild.hpp`, `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `src/apps/meshstudio/`, `src/apps/common`.
> **Backlog**: `../backlog/robotstudio.md`

## 1. Overview

### 1.1 Problem and background

The reference tool this product follows ships **two separate applications** — a device builder and a scene builder — over its own scene core, device builder, scene builder and builder base. Only its business logic is the reference: define a robot out of links, joints and visuals; assemble several devices and rigid objects into one workcell; pose the joints; inspect the frame tree; open and save packages.

This tree already owns that business in the robotics module:

- `vn::robotics::workcell` — `Workcell` (unique owner of every scene object), `Device` / `MotionDevice` (links, joints, DoF limits, home, IK), `RigidObject` (visuals + collisions), `Scanner`, and the `kinematics::Frame` / `kinematics::State` tree that poses all of them.
- `vn::robotics::io` — `DeviceIO` (`.vdevpkg`, loose `.vdev`) and `WorkcellIO` (`.vwspkg`, loose `.vcell`), over `vn::io::Vfs`, with no temporary directory.

What is missing is the product: `src/apps/robotstudio/` is an empty root. MeshStudio already proves the composition contract (`apps-product-template.md` 2.1–2.11): one product root, one product library, one content plugin, contributions by id and role, and test seams that split "business without a window" from "shell with widgets". RobotStudio is the second product to use that contract and differs from MeshStudio in exactly two facts: it has **one front end**, and it has **two document types**.

### 1.2 Goals

- One executable (`RobotStudio`, GUI), one content plugin and one product library (`RobotStudioKit`, SDK package `RobotStudio`).
- Two document types: `device` — one `Device` definition, opened from `.vdevpkg` / `.vdev`; `scene` — one `Workcell`, opened from `.vwspkg` / `.vcell`.
- Both documents open, edit in memory, announce one change, save back to the source they were opened from, and state truthfully what a save writes.
- One 3D view for both documents that draws the actual link geometry, picks an object and frames it.
- A structure panel, a properties panel and a joint panel; a Robot ribbon tab; an Open Backstage page; every surface binds a command name.
- A headless library that holds the business (read/save rules, scene edits, summaries) with no `vn::Appfw` and no `vn::Graphics` on its link line.

### 1.3 Non-goals

- No second executable, REPL or console front end in this round (`D2`); scripting/batch is a separate decision with its own consumer.
- No device-definition editing in the first round: `DeviceData` is immutable once `Device::init()` takes ownership, and a definition draft/builder is backlog (`RS1`).
- No undo in the first round (`D8`); no gizmo drag, multi-selection, IK-by-dragging or collision query UI (backlog `RS2`–`RS5`).
- No path planning, trajectory or controller I/O: the core module does not carry trajectories yet, and `proximity` is an interface layer without an FCL backend (`G8`).
- No rigid-object *role* (part / fixture / attachment): the Vine model has no such field today, so no panel or filter invents one (backlog `RS6`).
- No second document model, view registry, panel registry, ribbon, Backstage or command system.

### 1.4 One-paragraph conclusion

**RobotStudio is one GUI front end in front of one content plugin and one headless library; the plugin registers two document types — a `device` document that owns one `Device` and a `scene` document that owns one `Workcell` — and both answer the same scene-source shape to one view, so "show a robot" and "show a workcell" are one conversion instead of two products.**

```mermaid
flowchart LR
    G[RobotStudio.exe<br/>runGuiFrontEnd] --> S[app_shell]
    G --> P[plugins/vine/robotstudio]
    P --> D1[device document<br/>Device + State]
    P --> D2[scene document<br/>Workcell + State]
    P --> V[one RobotRenderView]
    P --> C[commands]
    C --> K[robotstudio::Kit]
    D1 --> K
    D2 --> K
    K --> RC[vn::RoboticsCore]
    K --> RI[vn::RoboticsIO]
    RI --> M[vn::Models]
    V --> GF[vn::Graphics]
```

## 2. Design Points

### 2.1 One product root, one front end, one plugin (G1, G2, G5, G12)

- **What**: `src/apps/robotstudio/` holds `kit/` (the library), `gui/main.cpp` (the only executable) and `plugins/robotstudio/` (the content plugin). The root calls `vn_begin_product(robotstudio PACKAGE RobotStudio)` and adds the three directories in that order, so the kit exists before its consumers.
- **Why**: the boot sequence, the crash identity, the log sink and the about facts are framework-owned and reused through `src/apps/common` (template 2.2/2.3); a second front end would be a second command surface with no consumer today.
- **Boundary**: the deviation from the template's "two thin front ends" checklist item is stated once in `F11` and in `ADR-2026-12-06-robotstudio-is-one-front-end-and-two-documents.md`. When a batch or scripting consumer appears it is a new decision, not a silent `cli/` directory (`G8`).

### 2.2 Two document types, one mechanism (G1, G4, G5)

- **What**: `DeviceDocument` (type id `device`) owns `std::unique_ptr<workcell::Device>` plus its own `kinematics::State` set up on the device's base frame. `SceneDocument` (type id `scene`) owns `std::unique_ptr<workcell::Workcell>` plus a `kinematics::State` set up on the workcell's world frame. Both derive `vn::appfw::Document`, expose a `changed` signal, `isDirty()`, `canClose()` and `save()`, and register their openers.
- **Why**: the two file formats already split the two concepts (`robotics-io-design.md` 2.2 / 2.3): a device **definition** and a workcell **instance set** have different ownership and different lifetimes. Registering them as document types — not as a mode flag inside one document — lets the shell's tab strip, the view registry and the command requirements talk about them by name (template 2.11, `appfw-document-model.md`).
- **Boundary**: a `device` document is *not* a one-object workcell: it has no world frame, no object tree and no other scene objects, and saving it writes a device package, never a scene package. Neither document copies the other's format rules; both ask the kit.

### 2.3 The robotics types stay owned by the robotics module (G13, G14)

- **What**: the documents own containers (`unique_ptr<Device>`, `unique_ptr<Workcell>`), and the objects inside them stay owned exactly as the module states: `Workcell` owns every `SceneObject`; `Device` owns its `DeviceData`, links and joints; the document owns the `kinematics::State` because a state is per-view session data, not per-definition.
- **Why**: `G13` — the modeling types keep identity and geometry in the module that defines them; a document that copied a link or a joint would create a second truth. `G14` — the state lives where its subject lives: a workcell or a standalone device poses independently, so each document owns one `State`, which is also what the module's API expects (`Device::getQ(state)`, `setQ(q, state)`).
- **Boundary**: the document holds no parallel frame tree, no copied joint list and no cached world transform; it re-asks `Frame::frameInWorld(frame, state)` when it needs a pose.

### 2.4 Both documents present one scene source to one view (G1, G7, G12)

- **What**: a plugin-private value `SceneSource` carries what a view needs to draw a posed scene: a root frame, a borrowed list of top-level `SceneObject`s and a `const kinematics::State&`. `DeviceDocument` answers `{ device->baseFrame(), {device}, state }`; `SceneDocument` answers `{ cell->worldFrame(), cell->objects(), state }`. `RobotRenderView` consumes that value and is registered for both type ids.
- **Why**: the presentation work — pose walk, geometry, materials, picking, highlight, framing, camera — is identical for both documents. Two view classes would be two copies that drift the moment one gains a feature (`G7`); two real consumers exist today, so the shape is not speculative (`G8`).
- **Boundary**: `SceneSource` is plugin-private, not kit API and not framework API. A future third document type answers the same three facts instead of adding a second view.

### 2.5 The robotics-to-graphics conversion lives in the plugin (G2, G13)

- **What**: a plugin-private `buildRobotScene(const SceneSource&)` (`RobotSceneBuild.hpp`) walks a `SceneSource` and produces a node tree plus two address tables: `objects[i] -> scene node`, and `geometry leaf -> (object index, link index, visual index)`. Poses come from `kinematics::Frame::frameInFrame` against the document's state - one transform node per object, per link and per visual; shapes become geometry through `graphics::geometryFromShape`; a visual's material is its inline material or the device library entry its `materialName()` names, converted once per source material.
- **Why**: `vn::Graphics` must not depend on `vn::robotics` (the layering is `base` <- `models`/`geom` <- `graphics` <- `appfw`, `G2`), and `vn::RoboticsCore` must not depend on `vn::Graphics` (`G13`: modelling stays modelling). The product plugin is the only image where both vocabularies meet, so it is the only correct owner of the walk.
- **Boundary**: the builder draws; it does not own or mutate the document, and it builds no `Scene` - the view attaches the returned tree to its own scene. A content change drops and rebuilds the whole scene in this round; incremental updates are a backlog item with a measured cost trigger (`RS7`).

### 2.6 The kit is the product's business, headless and published (G2, G10, G12)

- **What**: `robotstudio::Kit` (`kit/sdk/robotstudio/kit/`, implementation in `kit/src/`) holds:
  - reading and saving rules with a reason (`DeviceRead`, `WorkcellRead`, `readDeviceFile`, `readWorkcellFile`, `saveDeviceFile`, `saveWorkcellFile`) and the supported-extension lists the file parameters use;
  - scene-edit compositions: `addDevice`, `addRigidObject`, `removeObject`, `renameObject`, `mountObject`, `setObjectPose`, `applyHome`, `applyQ`, each answering an `EditResult {ok, changed, reason}`;
  - read-only summaries the panels display (`deviceSummary`, `sceneSummary`, `objectFacts`).
  It links `vn::RoboticsCore`, `vn::RoboticsIO`, `vn::Models`, `vn::MeshIO` and `vn::Progress`, and no `vn::Appfw` or `vn::Graphics`; it is the product's one published package (`find_package(RobotStudio)` gives `robotstudio::Kit`, with `ROBOTSTUDIO_KIT_ABI_VERSION` in its global header). The two document headers stay plugin-private.
- **Why**: a content plugin is a `MODULE` that no other image can link (template 2.4), so an algorithm inside it would exist only through plugin registration and no suite could drive it without a window. A product library is one image, one ABI and a headless test seam.
- **Boundary**: the kit holds no document, no widget, no view and no registration; "which document is current" is the plugin's question. The kit does not enter `VineTargets` — it is a product package, not a framework module (template `C4`).

### 2.7 Save means what the file format stores (G4, G6)

- **What**: `DeviceDocument::save()` writes the definition through `DeviceIO::savePkg` to the recorded source; `SceneDocument::save()` writes through `WorkcellIO::savePkg`. Joint values in a **scene** are document content (the package stores home and current q, `robotics-io-design.md` 2.3 / 3.1.2), so posing a scene device dirties the scene and the save writes it. Joint values of a **standalone device** are not part of `.vdevpkg`, so posing a device document is view state: it refreshes the view, announces no content change and never dirties the definition.
- **Boundary**: the loose forms (`.vdev`, `.vcell`) are READ-ONLY doors: `robotics::io` has a package writer only, so the kit refuses to write a loose path rather than putting a zip under a `.vdev` name. A document opened from one records its source and can be reloaded, but `save()` answers false and the content stays dirty.
- **Why**: a save that promises more than the format stores is the defect a user finds after closing. Making "what changed" equal "what a save writes" is one rule read in one place (`G4`), and it follows the formats instead of inventing a policy (`G6`).
- **Boundary**: dirty and close behaviour are the document's; no command and no panel decides them. Undo is not in this round, so `canClose()` refuses exactly a dirty document that has a source (`C10`).

### 2.8 A loaded document keeps the source and nothing else (G1, G4)

- **What**: the opener records `DocumentSource{u8"file", <path>}`; the document stores it and interprets it only in `save()` and in `reload_document`. No pristine copy of the loaded object is kept in memory: the file is the original.
- **Why**: a second copy is a second truth that is stale after a save (`G1`), and for a workcell it would be O(objects × geometry). MeshStudio's reload decision reached the same shape for the same reason (`meshstudio-reload.md`, `G10`).
- **Boundary**: a document opened from a non-file payload (a test fixture, a future in-memory copy) records no valid source, and `reload_document` answers `NotApplicable` for it.

### 2.9 Selection is view state addressed by object identity (G4, G11)

- **What**: `RobotRenderView` keeps the selected `raw_ptr<const SceneObject>` (and, when a leaf is picked, the link/visual pair inside it). The pick tool returns the graphics hit; the view translates it through the build's leaf table. A rebuild clears a selection whose object disappeared; `frame_selection` frames it.
- **Why**: selection is not saved, not dirty and not part of the document, so putting it on the document would make a view concern a content concern (`G4`); and the object pointer is the identity the workcell already has, so no second id space is introduced (`G1`).
- **Boundary**: the panels read the selection from the view, the view reads nothing from the panels. Multi-selection and gizmo editing are backlog (`RS2`).

### 2.10 Panels follow the current document; they own no state (G5, G11)

- **What**: three dock panels, ids `robotstudio.dock.structure`, `robotstudio.dock.properties`, `robotstudio.dock.joints`, built on one plugin-private base `RobotPanel`. The base owns the subscription shape: `DocumentManager::currentChanged`, the current document's `changed` and `poseChanged`, and the current view's `selectionChanged`. It resolves "the view that shows this document" through the central host on every event (`CentralDocumentHost::currentView()`, matched by document identity) and calls one of two hooks: `rebuild()` (another document, or new content - the panel may replace its widgets) and `onViewStateChanged()` (selection or pose moved - text and markers only).
- **Why**: a panel that cached a document copy or a snapshot of the tree would answer from a second truth (`G1`), and a panel that looked the document up on every paint would be an implicit refresh. One subscription shape shared by three panels keeps the panels honest and keeps the "which view shows this document" rule in one place (`G5`, `G11`).
- **Boundary**: the properties panel is read-only in this round; the structure panel toggles visibility (view state) and selects a row; the joint panel writes the state (2.11) and nothing else. No panel keeps a document pointer across a `currentChanged`, and none deletes widgets from a view-state hook (`C17`, `P8`).

### 2.11 The joint panel writes the state the view reads, and follows one save rule (G3, G6, G10)

- **What**: `RobotDocument::applyJointValues(device, q)` is the ONE pose write; the two documents decide what it means for their format: a scene commits one content change (its package stores joint values, 2.7), a standalone device fires `poseChanged` and stays clean. The joint panel writes at the END of a gesture - a slider release, or a keyboard/wheel step, which has no release - and never per drag tick. `RobotRenderView` answers `poseChanged` with `reposeRobotScene(build, state)`: the build records every node whose pose comes from the state, so the refresh rewrites those transforms and draws one frame, with no geometry, no rebuild and no selection loss. `buildRobotScene` poses through the same function, so a first pose and a later one cannot disagree.
- **Why**: a robot tool that cannot pose a joint is a viewer, and the panel is the smallest surface that proves the state plumbing works before commands and IK arrive. The difference between the two documents is the difference their formats write, stated once in 2.7 rather than twice in the panel (`G3`, `G6`). Re-posing instead of rebuilding is what makes a slider worth dragging: the per-gesture cost is a handful of matrix writes instead of a whole scene conversion (`G10`).
- **Boundary**: no per-slider command and no slider-owned undo; a future `set_joint_values` command uses the same kit helper when a script consumer exists (`RS8`). A panel never writes the state directly - it asks the document, which is what keeps the dirty rule out of the panel.

### 2.12 Commands are the vocabulary; surfaces bind names (G4, G12)

- **What**: first-round commands are `open_device` and `open_scene` (each declares an `input:file` parameter with the extensions the kit lists), `reload_document` (both document types, reads the source), `add_rigid_object` (file parameter; scene only), `remove_object`, `rename_object` and `mount_object` (scene only; text/choice parameters), and `frame_selection` (a view command). Save and close stay the shell's commands, because they act on whatever `Document` the dispatch resolved.
- **Why**: a command name is the identity a ribbon button, a Backstage item and a future script all read; a product-owned "save" would be a second policy over `Document::save()` (`G1`).
- **Boundary**: no per-command dialog; the declared parameter set is the only form (template 2.11, `appfw-command-arguments.md`). A command that needs a selection declares `needs_view` and answers `NotApplicable` in a host without one.

### 2.13 Failure has one shape and one place (G4, G11)

- **What**: every kit read/save/edit answers a value carrying a reason (`DeviceRead::reason`, `WorkcellRead::reason`, `EditResult::reason`); the command maps it to `Success` / `Failed` / `NotApplicable` once (the `commitModelEdit` shape), and the reason reaches the user through the command's message, not only the log.
- **Why**: a reader that throws a bare `std::runtime_error` loses the reason the user needs; a failed read must leave the document untouched, and a failed save must keep it dirty (`G4`). One mapping means the next command cannot answer differently for the same kit result (`G11`).
- **Boundary**: user-visible text is English at the source and translated through the product catalogue (2.14); the kit's reason is already user-shaped prose, so no second message table is built.

### 2.14 Resources and text belong to the product (G5, G6)

- **What**: the plugin ships `res/res.qrc` under the product-owned prefix `/robotstudio/icons`, and `vn_add_translations(... CONTEXT robotstudio ...)` for `res/translations/robotstudio_zh_CN.ts`.
- **Why**: an icon prefix and a translation context are identity, and an identity shared with another product collides at runtime (`G6`); the template makes the provider and the tab id carry the product id for the same reason (`C14`).
- **Boundary**: the shell keeps its own icons and text; the product adds resources, it does not replace a shell resource.

### 2.15 Build names: the executable is the product, the plugin target is prefixed (G1, G10)

- **What**: executable target and file `RobotStudio`; plugin target `vn_plugin_robotstudio` producing `robotstudiod.so` under `plugins/vine/robotstudio`; library target `robotstudioKit`, exported as `robotstudio::Kit` in the package `RobotStudio`.
- **Why**: template 2.10 — a target named `robotstudio` would be shadowed by the executable's basename, so `ninja robotstudio` would build the application and leave the plugin stale; the prefix makes the two spellings distinct by construction. The owner leads the real target name and the package's lower-case spelling is the namespace (`ADR-2026-12-04-a-package-names-its-own-targets.md`).
- **Boundary**: the product id `robotstudio` stays the plugin domain, the data folder and the crash/log name; the package name `RobotStudio` is what a third-party plugin's CMakeLists writes.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | One executable and the standard boot | `RobotStudio` builds `AppConfig` from `src/apps/common`, declares splash and `Render`, and calls `runGuiFrontEnd` | landed |
| F2 | `device` document | One `Device` from `.vdevpkg` / `.vdev`, its own `State`, change signal and save back to a package source | landed |
| F3 | `scene` document | One `Workcell` from `.vwspkg` / `.vcell`, its own `State`, change signal and save back to a package source | landed |
| F4 | Scene source and the shared view | One `RobotRenderView` registered for both type ids; pose walk, geometry, picking, highlight and framing | landed |
| F5 | Structure panel | Object → link/joint tree, per-object visibility and a selection readout, following the current document | landed |
| F6 | Properties panel | Read-only facts of the selected object (kind, metadata, counts, DoF limits) | landed |
| F7 | Joint panel | One slider per DoF of the current document's motion devices; scene edits dirty, device poses do not | landed |
| F8 | Commands, ribbon and Backstage | `open_device`, `open_scene`, `reload_document`, a Robot tab after `vine.tab.view`, and an Open page with both open commands | landed (the edit commands are `RS1`–`RS2`) |
| F9 | Kit | Read/save rules with reasons, scene-edit compositions, summaries; headless and published as `RobotStudio` | landed |
| F10 | Test seams | A headless kit suite, the plugin compiled into the GUI suite, and an installed-layout smoke | landed |
| F11 | Conformance and the stated deviation | The template's checklist, minus the second front end, with the reason and the trigger | partial |

### 3.2 F1 One executable and the standard boot

- **Behaviour**: `gui/main.cpp` declares the display name "Vine Robot Studio", the build's product id, the description, `config.splash.enabled = true` and `config.host.capabilities = HostCapability::Render`, then returns `apps::runGuiFrontEnd(config, argc, argv)`.
- **Constraints**: `C1`, `C2`, `C3`.
- **Requirements**: `R1`.
- **Acceptance**: `T1`.
- **Caveats**: `P1`.

### 3.3 F2 `device` document

- **Behaviour**: the type id is `device`. `open_device` reads the file through `kit::readDeviceFile` (on a worker, with progress) and installs a `DeviceDocument` built from the result; the opener records `DocumentSource{u8"file", path}`. The document exposes `device()`, `state()`, `changed`, `isDirty()`, `save()` and `canClose()`; `reload_document` replaces the device through an adopt path that clears dirty and broadcasts once.
- **Constraints**: `C4`, `C5`, `C9`, `C10`, `C11`.
- **Requirements**: `R2`, `R3`, `R4`, `R11`.
- **Acceptance**: `T2`, `T3`, `T4`.
- **Caveats**: `N2`, `P2`, `P3`.

### 3.4 F3 `scene` document

- **Behaviour**: the type id is `scene`. `open_scene` reads through `kit::readWorkcellFile` and installs a `SceneDocument`; the same lifecycle as F2 plus scene edits (`add_rigid_object`, `remove_object`, `rename_object`, `mount_object`, joint state on release), each of which calls one kit composition and announces one change.
- **Constraints**: `C4`, `C5`, `C9`, `C10`, `C11`, `C12`.
- **Requirements**: `R2`, `R3`, `R4`, `R9`, `R11`.
- **Acceptance**: `T2`, `T3`, `T5`, `T6`.
- **Caveats**: `N3`, `P2`, `P4`.

### 3.5 F4 Scene source and the shared view

- **Behaviour**: `RobotRenderView` is a `DocumentView` over a `RenderControl` and its `SceneView`; it builds the scene from the document's `SceneSource` through `buildRobotScene`, keeps the object/leaf tables, installs the pick tool (navigation keeps its unclaimed presses), draws the selected object by swapping its leaves to the view's one highlight material - each leaf gets its OWN material back on deselect - and frames a selection. It is registered for `device` and `scene`; a build with no objects leaves the scene blank.
- **Constraints**: `C6`, `C7`, `C13`.
- **Requirements**: `R5`, `R6`, `R7`.
- **Acceptance**: `T7`, `T8`.
- **Caveats**: `N1`, `P5`.

### 3.6 F5 Structure panel

- **Behaviour**: dock id `robotstudio.dock.structure`, two columns (name, kind). Rows are the document's own objects, nested by `SceneObject::parentObject()` (the world frame is a root, not a row); a device row expands to its link/joint chain - the base link first, then each joint and the link it carries - so a joint is shown where it sits between two links. Only object rows carry a check box, because visibility is a `SceneObject` decision and a link is not one; a row click asks the view to select the object the row belongs to (a joint row selects its device). The readout shows the selected element's pose in the source's root frame (`Frame::frameInFrame`) and the box the view itself would frame. Rows are rebuilt on a content change; a selection change only moves the marker (`C17`).
- **Constraints**: `C8`, `C13`, `C17`.
- **Requirements**: `R7`.
- **Acceptance**: `T9`.
- **Caveats**: `P6`, `P8`.

### 3.7 F6 Properties panel

- **Behaviour**: dock id `robotstudio.dock.properties`, a fixed set of rows whose text changes and whose unsupported rows are hidden. The document block (type, title, objects, devices, rigid objects, frames) is counted from the document's `SceneSource`; the selection block shows name and kind, and - for a device - device kind, model, metadata identity/serial/manufacturer/version, link/joint/DoF counts, visual/collision counts and joint ranges from `kit::deviceSummary` and the motion device's bounds; for a rigid object - its visual and collision counts. Read-only.
- **Constraints**: `C8`, `C13`, `C17`.
- **Requirements**: `R7`.
- **Acceptance**: `T9`.
- **Caveats**: `N4`.

### 3.8 F7 Joint panel

- **Behaviour**: dock id `robotstudio.dock.joints`. One group per motion device of the current document and one slider per degree of freedom, bounded by `lowerBounds()` / `upperBounds()` and initialised from `device->getQ(state)`. The end of a gesture writes the device's whole `Q` through `RobotDocument::applyJointValues`; a keyboard or wheel step writes at once, because it has no release. A refresh with the same devices re-syncs the slider positions instead of replacing the rows, so a write cannot delete the widget whose signal is still running (`C17`, `P8`).
- **Constraints**: `C9`, `C10`, `C13`, `C17`.
- **Requirements**: `R8`.
- **Acceptance**: `T10`.
- **Caveats**: `N2`, `N3`, `P8`.

### 3.9 F8 Commands, ribbon and Backstage

- **Behaviour**: the commands of 2.12 registered with `VN_DECLARE_COMMAND`; a tab `robotstudio.tab.robot` placed after `vine.tab.view` with groups `Document` (`reload_document`), `Scene` (`add_rigid_object`, `remove_object`, `rename_object`, `mount_object`) and `View` (`frame_selection`); a Backstage Open page (role `Open`, provider `robotstudio`) with two entries binding `open_device` and `open_scene`. Every button and entry binds a name and carries no logic.
- **Constraints**: `C8`, `C14`.
- **Requirements**: `R9`.
- **Acceptance**: `T11`.
- **Caveats**: `P7`.

### 3.10 F9 Kit

- **Behaviour**: the kit API of 2.6, one header per topic (`Load`, `SceneEdit`, `Summaries`), implementation split per topic. `readDeviceFile` / `readWorkcellFile` choose the loose-XML or package door by extension and return a reason on failure; `saveDeviceFile` / `saveWorkcellFile` write to the given path; `addRigidObject` reads the mesh through `vn::MeshIO` and builds a `RigidObject`; `mountObject` validates against `Workcell::changeObjectParent`; `applyHome` / `applyQ` write the `State`.
- **Constraints**: `C4`, `C12`, `C15`.
- **Requirements**: `R10`, `R11`.
- **Acceptance**: `T2`, `T5`, `T6`.
- **Caveats**: `N5`, `N6`, `P3`.

### 3.11 F10 Test seams

- **Behaviour**: a new headless suite links `robotstudio::Kit` and no `vn::Appfw` (the link line is the boundary's proof); the GUI suite includes the plugin's header-only documents, scene walk, view and three panels and compiles its payload sources - the same openers `load()` registers - so it drives them; an installed-layout CTest (`robotstudio_product_layout`) pins the executable name, the plugin under `plugins/vine/robotstudio`, the shared shell root and the product package's `RobotStudioConfig.cmake`. There is no console suite because there is no console front end.
- **Constraints**: `C16`.
- **Requirements**: `R12`.
- **Acceptance**: `T12`.
- **Caveats**: `P1`.

### 3.12 F11 Conformance and the stated deviation

- **Behaviour**: the product is reviewed against the template's checklist; item 2 ("two thin front ends") is deviated from on purpose: one executable, because no consumer needs a second command surface. Every other item keeps its rule and its proof.
- **Constraints**: `C1`–`C16`.
- **Requirements**: `R12`.
- **Acceptance**: `T12`.

## 4. Public Interface

### 4.1 The existing surface the product builds on

| Interface | Contract | Notes |
|---|---|---|
| `Workcell` | owns every scene object; `addObject` / `removeObject` / `changeObjectParent` / `changeObjectName` derive the tree from frames | `src/robotics/core/sdk/vine/robotics/workcell/Workcell.hpp` |
| `Device` | one definition plus scene identity; `init(DeviceData)`, `links()`, `joints()`, `getQ(state)` / `setQ(q, state)` | same directory |
| `MotionDevice` | home, joint bounds and limits; `kinematics()` -> `SerialKinematics` | same directory |
| `RigidObject` | a `RigidBody` of visuals and collisions, no joints | same directory |
| `Frame` | the pose carrier; `frameInWorld(frame, state)` is the only world-pose query | `kinematics/Frame.hpp` |
| `State` | one `QState` per frame tree, keyed by the tree root | `kinematics/State.hpp` |
| `SerialKinematics` | `solveIK(pose, guess)` and the `setIKSolverType` choice | `kinematics/SerialKinematics.hpp` |
| `DeviceIO` | `.vdevpkg` / `.vdev` load and save over a path or a `Vfs` | `robotics-io-design.md` 3.1.1 |
| `WorkcellIO` | `.vwspkg` / `.vcell` load and save over a path or a `Vfs` | `robotics-io-design.md` 3.1.2 |
| `Document` | `typeId` / `title` / `isDirty` / `canClose` / `source` / `save` | `appfw-document-model.md` |
| `DocumentManager` | `registerType`, `registerOpener`, `open`, `create`, `currentChanged` | same page |
| `Scene` | the graphics scene the view fills | `graphics-scene.md` |
| `geometryFromShape` | one `models::Shape` -> one `graphics::Geometry` | `src/viz/graphics/sdk/vine/graphics/Geometry.hpp` |
| `sceneFromModel` | the model-to-scene walk whose leaf table is the shape RobotSceneBuild copies for workcells | `src/viz/graphics/sdk/vine/graphics/SceneBuild.hpp` |
| `DocumentViewRegistry` | one view factory per document type id | `appfw-render-view.md` |
| `DockPanelManager` | the panel registry: `createDockPanel` with a product-prefixed id | `appfw-app-hosts.md` |

### 4.2 The product's own surface (planned)

| Interface | Contract | Notes |
|---|---|---|
| `robotstudio::Kit` | the product library: read/save, scene edits, summaries | planned; not in the tree yet <!-- drift-ok --> |
| `readDeviceFile` / `readWorkcellFile` | path + `ProgressRange` -> owning read result with a reason | planned <!-- drift-ok --> |
| `EditResult` | `ok`, `changed`, `reason` for one kit composition | planned <!-- drift-ok --> |
| `DeviceDocument` | type `device`; one `Device` + `State` + `changed` + `save` | plugin-private (`DeviceDocument.hpp`) |
| `SceneDocument` | type `scene`; one `Workcell` + `State` + `changed` + `save` | plugin-private (`SceneDocument.hpp`) |
| `SceneSource` | root frame + borrowed objects + `State`, what the view reads | plugin-private (`RobotDocument.hpp`) |
| `RobotDocument` | content that is a posed scene: the `sceneSource()` both documents answer, plus the one pose write and its `poseChanged` | plugin-private (`RobotDocument.hpp`) |
| `RobotSceneBuild` | `SceneSource` -> node tree + object/leaf address tables + the posed nodes (`buildRobotScene`) | plugin-private (`RobotSceneBuild.hpp`) |
| `reposeRobotScene` | re-applies the recorded poses from one state: the whole cost of a joint change | plugin-private (`RobotSceneBuild.hpp`) |
| `RobotRenderView` | the one view, registered for both type ids; `objectBounds` answers the box it would frame | plugin-private (`RobotRenderView.hpp`) |
| `RobotPanel` | follow the current document and its view; `rebuild()` vs `onViewStateChanged()` | plugin-private (`RobotPanel.hpp`) |
| `RobotStructurePanel` / `RobotPropertiesPanel` / `RobotJointPanel` | the three docks (`robotstudio.dock.structure` / `.properties` / `.joints`) | plugin-private (`Robot*Panel.hpp`) |

### 4.3 Build contract

| Interface | Contract | Notes |
|---|---|---|
| `vn_begin_product` | `robotstudio PACKAGE RobotStudio`: id stated once, package named once | inherited by the subtree |
| `vn_add_library` | `Kit` inside the product root joins `RobotStudioTargets` and is marked host-shipped | no `VineTargets` membership |
| `vn_add_plugin` | builds `vn_plugin_robotstudio`, installs under `plugins/vine/robotstudio` | target name is not the executable's |
| `vn_add_product` | builds the GUI leaf `RobotStudio` from the inherited id | one call, one executable |
| `vn_add_translations` | context `robotstudio`, catalogue under `res/translations` | loaded before `load()` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

| # | Constraint |
|---|---|
| C1 | A front end's `main` states only its display name, description, splash switch and `Render` bit; identity, crash, log and boot come from `src/apps/common`. |
| C2 | The product id is read from the build (`apps::kProductId`), never written as a literal in `main.cpp`. |
| C3 | The GUI leaf declares `Render`; the leaf adds `Widgets`. |
| C4 | The kit links `vn::RoboticsCore`, `vn::RoboticsIO`, `vn::Models`, `vn::MeshIO` and `vn::Progress`; it never links `vn::Appfw` or `vn::Graphics`, and no document, view or widget type appears in its headers. |
| C5 | The document surface (type, then openers, then commands) is registered before any widget contribution, and the window the load resolved is passed to each installer. |
| C6 | The view is registered only when the host reports `Widgets` and `Render`; panels, ribbon and Backstage need `Widgets`. |
| C7 | A scene node is built only by `RobotSceneBuild`; no other unit maps a robotics type to a graphics type. |
| C8 | A panel, ribbon button or Backstage item binds a command name or calls a kit summary; it carries no edit logic of its own. |
| C9 | One in-place edit announces one content change; a command or a panel never calls `commitChange()` twice for one act. |
| C10 | `canClose()` refuses exactly a dirty document that has a valid source; undo is absent and is stated as absent. |
| C11 | `save()` writes only through the source the opener recorded and the format that source names; a failed save keeps the document dirty. |
| C12 | Scene edits are kit compositions over `Workcell`; a command or panel never re-implements a name check, a cycle check or a mount rule. |
| C13 | Selection is view state (an object pointer plus an optional link/visual pair); it is never stored on a document, never saved and never dirties. |
| C14 | Every product-owned contribution id carries `robotstudio` (`robotstudio.tab.*`, `robotstudio.dock.*`, Backstage provider `robotstudio`, icon prefix `/robotstudio/icons`); a command name stays unprefixed. |
| C15 | The view and the builder own no document and no robotics object; every pointer they keep is borrowed for as long as the current document lives, and a rebuild drops all of them. |
| C16 | A test links `robotstudio::Kit` or compiles the plugin sources; it never re-implements a kit rule and never asserts a copy of a build constant. |
| C17 | A panel refreshes from the document and the view and keeps no snapshot; a refresh caused by a view-state signal (`selectionChanged`, `poseChanged`) updates text and markers only and never replaces its own widgets. |

### 5.2 Requirements

| # | Requirement |
|---|---|
| R1 | `RobotStudio` boots with the splash, reports `Widgets` and `Render`, and logs under the product id. |
| R2 | Both type ids are registered and listed with a display name; neither declares a `create` factory (only a payload opens one). |
| R3 | Opening a package, editing it and saving it produces a file that loads back to the same object names, frame poses and joint values. |
| R4 | `reload_document` reads the recorded source, replaces the content in the same document, clears dirty and broadcasts once; a failed read leaves the document untouched. |
| R5 | The view draws both documents and shows a device's links posed by the current joint state. |
| R6 | A pick selects the object whose visual was hit and no overlay steals the hit; `frame_selection` frames it. |
| R7 | The structure and properties panels follow `currentChanged` and the document's `changed`, and show the selected row. |
| R8 | The joint panel writes the state the view reads; a scene release dirties the scene once, a device release does not dirty. |
| R9 | Every command is reachable from its declared surface, and each command that needs a document or a view answers `NotApplicable` without one. |
| R10 | The headless suite exercises the kit with no `vn::Appfw` on its link line. |
| R11 | A failed read or save reaches the command's message with the kit's reason. |
| R12 | The installed layout matches the build contract of 4.3, and the GUI suite drives both documents. |

### 5.3 Invariants

| # | Invariant |
|---|---|
| N1 | A scene node or geometry leaf never outlives the document it was built from; a content change drops the whole build. |
| N2 | A device document's joint pose is view state and is never written by `save()`. |
| N3 | A scene document's joint values, home and object tree are document content and are written by `save()`. |
| N4 | The robotics module owns object identity and geometry; the document owns containers and the `State`; the view owns nothing but its own scene and selection. |
| N5 | `Workcell` is the only owner of scene objects; no document, panel or view holds a second owning pointer. |
| N6 | A `State` is keyed by the frame tree it was set up on; a document uses its own state for every pose query and never mixes two trees. |
| N7 | The kit answers values and reasons; it never throws for a user-caused failure and never logs in place of answering. |

## 6. Caveats and Traps

### 6.1 P1 One executable that forgets `Render`

- **How it fails**: the product boots reporting only `Widgets`; the view registration is guarded on `Render`, so both documents open with no 3D area and the product looks broken although a backend is installed.
- **How to detect it**: `--list-plugins` (or the host profile it prints) reports the capability set; the GUI's declaration is the source, not a guess from the registry.
- **How to prevent it**: `config.host.capabilities = HostCapability::Render` in `gui/main.cpp` before `runGuiFrontEnd`, exactly as MeshStudio does.

### 6.2 P2 A device document that saves nothing the user changed

- **How it fails**: a user poses a robot in a device document, sees the pose, closes the document after `save`, and the pose is gone; or the document reports dirty for a change no file will contain.
- **How to detect it**: `isDirty()` becomes true after a slider move on a device document; a save writes a package whose joint values differ.
- **How to prevent it**: 2.7's rule in one place — a device pose announces a view refresh, not a content change; only definition edits (backlog `RS1`) dirty a device.

### 6.3 P3 A read that throws away the reason

- **How it fails**: the opener or the command catches `std::runtime_error`, logs it and answers a generic failure; the user sees "could not open" with no file, no element and no reason, and the failing rule is only in the log.
- **How to detect it**: a failed open's command message does not contain the kit's own sentence; a broken package is indistinguishable from a missing one.
- **How to prevent it**: the kit returns `DeviceRead` / `WorkcellRead` with a reason; the command maps it once (2.13) and shows it.

### 6.4 P4 A scene edit that announces twice, or not at all

- **How it fails**: a kit composition mutates the workcell, the command calls `commitChange()`, and the panel or the command also announces, so the view rebuilds twice and an undo entry (when it exists) records two states; or the reverse — the composition changes and nothing announces, so the view is stale.
- **How to detect it**: count the `changed` emissions for one edit; count scene rebuilds in one frame.
- **How to prevent it**: the composition returns `changed`, and exactly one caller announces (`C9`); the panels never announce.

### 6.5 P5 A selectable overlay that steals the pick

- **How it fails**: the selection highlight is itself a geometry the picker can hit, so the second click selects the highlight instead of the object, and the selection appears to toggle for no reason.
- **How to detect it**: click an already selected object twice; the selection changes or clears.
- **How to prevent it**: this round highlights a whole object by swapping its leaves to one highlight material, so it adds no overlay geometry and the caveat cannot arise; it binds the first per-element overlay, which is the shape MeshStudio's triangle highlight already uses (a dedicated layer, excluded from the pick mask).

### 6.6 P6 A panel that caches the tree

- **How it fails**: the structure panel builds rows once, the document changes through a command, and the panel keeps showing a removed object; clicking it selects an object that no longer exists.
- **How to detect it**: remove an object and look at the panel; the row survives, or a selection names a dead pointer.
- **How to prevent it**: rebuild from the document on every `currentChanged` and `changed`, and clear a selection whose object is gone (`C13`).

### 6.7 P7 A surface that binds the wrong command name

- **How to fail**: a ribbon button or Backstage entry spells a command name that was never registered, so it is permanently disabled or silently does nothing.
- **How to detect it**: the ribbon/Backstage policy test lists the resolved items; a name with no registered command is visible there.
- **How to prevent it**: bind names from the same constants the registration uses, and keep the surface test that asserts the exact item set (MeshStudio's ribbon policy test is the shape).

### 6.8 P8 A panel that rebuilds from inside a slider's signal

- **How it fails**: the joint panel commits on `sliderReleased`; a scene's write announces `changed`; the panel's `changed` handler replaces the slider rows, and the widget whose handler is still running is deleted - Qt aborts, or the gesture corrupts the next event.
- **How to detect it**: drag a scene joint and release; a crash inside `QSlider`, or rows that vanish mid-gesture, is this trap. A debug build shows the rows being deleted while the release handler is on the stack.
- **How to prevent it**: the panel tells "the same devices, new values" (re-sync the slider positions) from "a different device set" (rebuild the rows), and `onViewStateChanged()` never touches the widget set (`C17`). The same rule is why the properties panel only ever changes label text.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Two executables (a device builder and a scene builder), as the reference tool ships | Two boots, two plugin loads and a copy of the view logic for one model that is already shared; the user's decision is one executable (`G1`, `G5`, `G7`) | `../decisions/ADR-2026-12-06-robotstudio-is-one-front-end-and-two-documents.md` |
| D2 | One document type with a "device or scene" mode flag | A mode hides two lifetimes and two file formats behind one type id; commands, views and panels would branch on a flag instead of reading a type (`G1`, `G4`) | same ADR |
| D3 | A device document as a one-object workcell | The device package is not a workcell package; wrapping one in the other invents a world frame and an object tree the file does not contain (`G13`) | same ADR |
| D4 | The workcell-to-scene walk inside `vn::Graphics` or `vn::RoboticsCore` | Graphics must not learn robotics and robotics must not learn graphics; the product plugin is the only image that sees both (`G2`, `G13`) | same ADR |
| D5 | The business inside the content plugin | A `MODULE` cannot be linked; no headless suite could reach the rules (`G2`, `G10`) | same ADR |
| D6 | A console front end now | No consumer; a second command surface would be maintained for nobody (`G8`) | same ADR |
| D7 | Device-definition editing in the first round | `DeviceData` is immutable after `init()` and no draft/builder exists; building one is its own capability with its own consumer (`G8`) | backlog `RS1` |
| D8 | Undo in the first round | A workcell snapshot cost has not been measured, and the formats give a re-read alternative; choosing now would be an assertion (`G10`) | backlog `RS3` |
| D9 | A rigid-object role (part / fixture / attachment) carried only by the product | The model does not have the field; a product-side table would be a second classification that the IO does not round-trip (`G1`, `G13`) | backlog `RS6` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | The executable boots with the splash and reports `Widgets` and `Render` | CTest installed-layout smoke plus a host-profile assertion |
| T2 | A device package opens, saves and reopens to the same names and frame poses | headless kit suite: device round-trip through `readDeviceFile` / `saveDeviceFile` |
| T3 | Both document types are registered with no `create` factory and a display name | GUI suite: `DocumentManager::types()` after plugin load |
| T4 | `reload_document` replaces content in the same document, clears dirty and leaves it untouched on failure | GUI suite, one case per outcome |
| T5 | Scene edits (add, remove, rename, mount) answer one `EditResult` and one `changed` | headless kit suite plus a GUI suite emission count |
| T6 | Mounting onto an invalid or cyclic frame is refused with a reason and changes nothing | headless kit suite |
| T7 | The view draws a device and a scene, and the links are posed by the document's state | GUI suite `RobotStudioTest`: object/leaf rows, one node per object, and a link-pose readout against `frameInFrame` |
| T8 | Picking selects the hit object and the highlight does not steal the pick | GUI suite, the MeshStudio overlay shape |
| T9 | The structure and properties panels follow `currentChanged`, `changed` and `selectionChanged`, list the document's objects with the selected row, and read the document's counts | GUI suite `TheStructurePanelListsTheSceneAndDrivesTheView`, `ThePropertiesPanelReadsTheDocumentAndTheSelection` |
| T10 | A scene joint release dirties once; a device joint release does not dirty, and the view re-poses the nodes it already had | GUI suite `TheJointPanelPosesADeviceWithoutDirtyingIt`, `TheJointPanelDirtiesASceneBecauseItsPackageStoresThePose` |
| T11 | Ribbon and Backstage bind the declared command names only | GUI suite ribbon/Backstage policy test |
| T12 | The installed layout is `RobotStudio` + `plugins/vine/robotstudio` + the `RobotStudio` package | CTest installed-layout smoke |

## 9. Status and Evolution

### 9.1 Current Status

Batch 1 is landed: `src/apps/robotstudio/` holds the kit, the GUI front end and the content plugin; the plugin registers
`device` and `scene` with four openers, the three file commands, the Robot ribbon tab and the Open Backstage page. The
headless suite drives the kit with no `vn::Appfw` on its link line.

Batch 2 is landed: both documents derive `RobotDocument` and answer one `SceneSource`; `buildRobotScene` is the only
robotics-to-graphics walk; `RobotRenderView` is registered for both type ids, picks an object, highlights it, frames it
and keeps visibility as view state.

Batch 3 is landed: the three panels (`robotstudio.dock.structure` / `.properties` / `.joints`) follow the current
document and its view on one base; the joint panel writes a device's pose through the document, which re-poses the
view's existing nodes, and a scene's through one committed edit, because its package stores joint values. No editing
command exists yet (`RS1`–`RS2`), and `canClose()` still accepts a dirty document (`RS9`).

### 9.2 Known Gaps and Backlog

| Item | What | Trigger |
|---|---|---|
| `RS1` | Device-definition editing (links, joints, DoF, visuals, collisions, materials, metadata) through a draft that produces a new `DeviceData` and re-inits the device | a user needs to build or repair a robot in this product, not only use one |
| `RS2` | Multi-selection and a transform gizmo (move/rotate a rigid object or a frame) | a user asks to place an object by dragging it |
| `RS3` | Undo for both documents (snapshot shape and cost to be measured) | a user asks to undo an edit after a save-less session |
| `RS4` | IK-by-dragging a TCP, with solver choice | a user asks to pose the robot by its tool |
| `RS5` | Collision query and display | `vn::robotics::proximity` gains an FCL (or other) backend |
| `RS6` | A rigid-object role in the model (part / fixture / attachment), if the model gains it | a consumer needs the classification in the package |
| `RS7` | Incremental scene updates instead of a full rebuild | a measured rebuild cost on a large workcell becomes visible |
| `RS8` | A batch/script front end over the same commands | a scripting or automation consumer exists |
| `RS9` | A save prompt and a refusing close | a user asks to keep a dirty edit, or closes a dirty document and expects a question (today `canClose()` accepts, because no prompt exists to answer) |

### 9.3 Compatibility and Migration

- The product is new: no existing document, plugin id or command name is renamed.
- `robotstudio` is already the reserved product id and plugin domain (`AppConfig.hpp` names it); this design takes it, not a new spelling.
- `ROBOTSTUDIO_KIT_ABI_VERSION` starts at `1u` when the kit lands and moves on signature, struct-layout or enum-width changes.

## 10. References

### 10.1 Code

- `src/robotics/core/sdk/vine/robotics/workcell/Workcell.hpp`, `Device.hpp`, `MotionDevice.hpp`, `RigidObject.hpp`, `SceneObject.hpp`, `Visual.hpp`, `RigidBody.hpp` — the model the documents own.
- `src/robotics/core/sdk/vine/robotics/kinematics/Frame.hpp`, `State.hpp`, `Q.hpp`, `SerialKinematics.hpp`, `KinematicsBase.hpp` — poses, state and IK.
- `src/robotics/io/sdk/vine/robotics/io/DeviceIO.hpp`, `WorkcellIO.hpp` — the two file formats and their VFS packaging.
- `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `SceneBuild.hpp`, `Scene.hpp`, `Group.hpp`, `StateNode.hpp` — what the view builds.
- `src/apps/meshstudio/`, `src/apps/common`, `cmake/VineProductHelper.cmake`, `cmake/VinePluginHelper.cmake` — the composition contract this product follows.

### 10.2 Documents and ADRs

- `apps-product-template.md` — the product composition and its conformance checklist.
- `meshstudio.md` 2.1–2.11 — the reference product's split (front ends, library, plugin, documents, surfaces, tests).
- `meshstudio-reload.md` — the source-record and reload shape reused by `reload_document`.
- `robotics-io-design.md` 2.2–2.4, 3.1.1–3.1.2 — the device/workcell XML and package mapping.
- `robotics-proximity-design.md` 2.1–2.2 — why collision is not in this round.
- `appfw-document-model.md`, `appfw-command-arguments.md`, `appfw-backstage.md`, `appfw-ribbon.md` — the framework surfaces the product uses.
- `../decisions/ADR-2026-12-06-robotstudio-is-one-front-end-and-two-documents.md` — the decision this page implements.

### 10.3 External Sources

- The reference tool at `/home/sa/vmr` (not part of this repository): its device builder, scene builder, scene core and builder base are the business reference only; none of its code, types or file formats are adopted.
