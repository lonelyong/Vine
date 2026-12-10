# Robot Studio — the device and workcell product

> **Status**: draft (batch 1 landed: the boot, `robotstudio::Kit`, the two document types with their openers, `open_device` / `open_scene` / `reload_document`, the Edit tab and the Open Backstage page; batch 2 landed: the document family seam `RoboticsDocument`/`SceneSource`, the scene walk and the one 3D view registered for both type ids; batch 3 landed: the structure, properties and joint panels, the joint write and the re-pose path; batch 4 landed: the device-builder surface - a new definition from one base link, `add_link`, the link list and the link information panels, and the panel classes named after their subject; batch 5 landed: the link-level edit surface - `rename_link`, `remove_link`, `set_joint`, their rules in the kit, the link list's context actions, the link information form's name/joint fields, the source-aware close rule, the pose-preserving install and the two joint-panel refresh fixes; batch 6 landed: the scene object edit surface - `add_rigid_object`, `rename_object`, `mount_object`, `remove_object`, the structure tree's context menu, the kit's separated mesh read, and the structure edit that rebuilds the state and keeps the surviving devices' pose; batch 7 landed: the material library - the `Materials` panel, `add_material` / `set_material_color` / `remove_material`, and the recolour rule that replaces the shared material object and rebinds its visuals; batch 8 landed: the visual material assignment - `assign_visual_material`, the kit's both-halves binding rule and the link information panel's Visual tab; batch 9 landed: link re-parenting - `set_link_parent`, the kit's base-link and cycle rules and the link information form's parent row; batch 10 landed: the joint dock becomes the teaching panel - `robotstudio.dock.teaching`, a scene-only surface that states why a device document has no rows; batch 11 landed: device kinds and creation - `kit::deviceKinds()` as the closed kind table, `create_device` / `create_scene`, the New menu and a create factory for the scene type; batch 12 landed: saving - one write path per document, `saveExtensions()` stating the package, and the shell's `save_document_as` in the Document group; batch 13 landed: one chain walk (`kit::deviceChain` / `carrierJoint`) shared by both chain surfaces, and the framework's one answer to "which document host belongs to this window"; batch 14 landed: the framework docks a panel where it belongs, closing one
hides it, and the Edit tab's Panels group brings it back; batches 15-17 refined the dock-panel framework; batch 18 landed: one document family owns its format rules (read, write, reload) and the product's document types are one list; batch 19 landed: the panel layer's one fact row (`FactRow`), one class per header (`LinkEditForm`, `ProductText`), and the joint value read from the document's own state; the remaining definition edits and undo are backlog; batch 26 landed: the link information panel's identity strip and page layout, and collision bodies on both document types - one `add_collision` / `remove_collision` pair over `RoboticsDocument::addCollision()` / `removeCollision()`, the owner-agnostic `CollisionSpec` / `addCollisionBody()` rule in `GeometryEdit.hpp`, and the link panel's `CollisionEditForm`; batch 27 landed: the body owner seam - `IRigidBody` implemented by `Link` and `RigidObject`, the `RigidBody` value type and `body()` removed, and the kit's collision verbs stated on the interface (kit ABI `4u`)); batch 29 landed: the plugin's six layer directories and one `.cpp` per class (2.35); batch 30 landed: one edit rule and one collision-shape vocabulary behind the collision verbs - `DeviceDocument::applyDefinitionEdit()`, one kit-result mapping for every edit command, and `collisionShapeName()` / `collisionShapeFromName()` / `collisionShapes()` (2.33)); batch 31 landed: a geometry is a
shape and a placement - the kit's `GeometryTypeInfo` / `GeometrySource` / `GeometrySpec` / `buildShape()` /
`addVisualBody()` replace the collision-only spec (kit ABI `5u`), the Visual and Collision pages share one
`GeometryEditForm`, and `add_visual` / `remove_visual` join `add_collision` / `remove_collision` (2.33, 2.36, F24/F25);
batch 32 landed: an existing geometry is replaced at its row - `set_collision` / `set_visual` over the kit's
`setCollisionBody()` / `setVisualBody()` and the owner verbs, plus the panel's Replace button and its prefill
(2.37, F26); batch 33 landed: a workcell is assembled from two kinds of object - `kit::addDevice()` and `add_device`
place a device definition into a scene through the structure edit, the Edit tab's `Object` group and the tree's menu
carry both imports (2.38, F27); batch 34 landed: the panel toggles left the editing tab for a page of their own
(2.39, F23); batch 35 corrected where that page lives - the shell's is the render page, titled Render, and the product
states its own View page (2.39); batch 37 recorded the entry rule - a command earns a surface entry by its subject, so
the ribbon carries what has none (2.40, D21); batch 38 applied that rule too broadly - the ribbon's `Link` group went,
which left a create verb with no visible door; batch 39 corrected it: `add_link` is back beside the other creates, and
the row's verbs stay on the row (2.40, T49); batch 40 gave the surface a refusal policy - a refusal about which document
is open hides its group, everything the moment can remove keeps its greyed entry (2.41, T40/T50, `ADR-2026-12-08`);
batch 41 gave the Backstage its Save page - `save_document` / `save_document_as`, ordered after Open by role - so a
write has a visible door again (2.32); batch 42 titled the editing tab `Edit` (`robotstudio.tab.edit`) because it
edits a device OR a workcell, not the product (2.32); batch 43 grouped the View page's toggles by the subject each
panel shows - `Document` / `Device` / `Scene` - because a group names its entries' subject (2.26, F23); batch 44 gave
the product its close question - a dirty document asks save / discard / cancel through the application's seam, after
the busy gate and with a save-as for a document that has no source (`2.7`, `F28`, `C10`, `T51`); batch 45 asked the
same question at QUIT - the window's close gate runs work first, then every unsaved document, then work again
(`2.7`, `F28`, `F29`, `C37`, `T52`); batch 49 gives every picture its frame-rate readout (`F4`, `T53`); batch 50
added the scene's third object kind, a coordinate (`2.42`, `F30`, `T54`)); batch 51 shaped a teaching row as a dial (`F7`, `T55`), batch 52 gives the scene's three creates one shared dialog (`2.43`, `F31`, `T57`, `T58`), batch 53 lets a teaching drag pose the scene live (`2.30`, `T59`), and batch 54 made that dialog the FRAMEWORK'S declaration form plus the open document's names, one form for all four creates (`2.43`, `F31`, `T57`, `T58`), batch 55 gave the teaching panel's fixed shell a `.ui` file (`F7`, `2.34`), and batch 56 docked the two list panels on the left and every fact/edit surface on the right (`2.26`), and batch 57 gave a cell's objects a pose panel (`2.44`, `F32`, `T60`); batch 58 refined that batch's seams - the pose convention into `PoseConvention.hpp`, `SceneSource` beside its own name, and one `ReferenceFramePicker` for both frame pickers (`2.44`); batch 59 gave a device definition its information page - metadata, the recorded IK solver and the misc parameters edited in place (`2.45`, `F33`, `T61`, `T62`), applied that solver at `init()` so an installed definition answers what it records, and added the cone/ellipsoid rows and the material picker (`F25`, `F17`)); batch 60 made the scanner a buildable kind and gave its rig a surface - a link's optical role, its pinhole numbers and the measurement volume (`2.46`, `F34`, `T63`)
> **Last verified**: 2026-12-10
> **Scope**: the `robotstudio` product — one GUI front end, one content plugin, the product library (`robotstudio::Kit`), the two document types (`device`, `scene`), and the view, panels, ribbon and Backstage pages those documents own. It excludes the robotics core and IO contracts (`robotics-io-design.md`, `robotics-proximity-design.md`), the host contract (`appfw-app-hosts.md`), and the graphics scene vocabulary (`graphics-scene.md`, `graphics-geometry.md`).
> **Sources**: `src/robotics/core/sdk/vine/robotics/workcell/Workcell.hpp`, `src/robotics/core/sdk/vine/robotics/workcell/Device.hpp`, `src/robotics/core/sdk/vine/robotics/workcell/MotionDevice.hpp`, `src/robotics/core/sdk/vine/robotics/workcell/RigidObject.hpp`, `src/robotics/io/sdk/vine/robotics/io/DeviceIO.hpp`, `src/robotics/io/sdk/vine/robotics/io/WorkcellIO.hpp`, `src/viz/graphics/sdk/vine/graphics/SceneBuild.hpp`, `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `src/apps/meshstudio/`, `src/apps/common`.
> **Backlog**: `../backlog/robotstudio.md`

## 1. Overview

### 1.1 Problem and background

The reference tool this product follows ships **two separate applications** — a device builder and a scene builder — over its own scene core, device builder, scene builder and builder base. Only its business logic is the reference: define a robot out of links, joints and visuals; assemble several devices and rigid objects into one workcell; pose the joints; inspect the frame tree; open and save packages.

This tree already owns that business in the robotics module:

- `vn::robotics::workcell` — `Workcell` (unique owner of every scene object), `Device` / `MotionDevice` (links, joints, DoF limits, home, IK), `RigidObject` (visuals + collisions), `Scanner`, and the `kinematics::Frame` / `kinematics::State` tree that poses all of them.
- `vn::robotics::io` — `DeviceIO` (`.rsdev` package; an internal XML seam remains for the loose-workcell loader) and `WorkcellIO` (`.rscell` package, with a loose `.vcell` loader the product does not expose), over `vn::io::Vfs`, with no temporary directory.

What is missing is the product: `src/apps/robotstudio/` is an empty root. MeshStudio already proves the composition contract (`apps-product-template.md` 2.1–2.11): one product root, one product library, one content plugin, contributions by id and role, and test seams that split "business without a window" from "shell with widgets". RobotStudio is the second product to use that contract and differs from MeshStudio in exactly two facts: it has **one front end**, and it has **two document types**.

### 1.2 Goals

- One executable (`RobotStudio`, GUI), one content plugin and one product library (`RobotStudioKit`, SDK package `RobotStudio`).
- Two document types: `device` — one `Device` definition, opened from its `.rsdev` package; `scene` — one `Workcell`, opened from its `.rscell` package.
- Both documents open, edit in memory, announce one change, save back to the source they were opened from, and state truthfully what a save writes.
- One 3D view for both documents that draws the actual link geometry, picks an object and frames it.
- A scene object tree panel, a properties panel, a teaching panel, a link list, a link's information panel and a material list; the builder surfaces rename/remove/append/re-parent a link and edit a joint through commands, the link information panel binds a library material to one of a link's visuals, the object tree adds, renames, mounts and removes scene objects through commands, and the material list adds/recolours/removes a device's named materials; a Robot ribbon tab; an Open Backstage page; every surface binds a command name.
- A headless library that holds the business (read/save rules, scene edits, summaries) with no `vn::Appfw` and no `vn::Graphics` on its link line.

### 1.3 Non-goals

- No second executable, REPL or console front end in this round (`D2`); scripting/batch is a separate decision with its own consumer.
- No device-definition editing beyond what the catalogue and the per-subject pages state: `DeviceData` is immutable once `Device::init()` takes ownership, so an edit produces a complete new definition. Rename, remove, append, re-parent, one joint's axis/limits/pose, the materials, a visual's material binding, a body's geometries (created, removed and rewritten in place), the identity and misc parameters, and a scanner link's optics are landed (`F14`, `F15`, `F17`, `F18`, `F19`, `F24`-`F26`, `F33`, `F34`); a multi-DoF joint's per-degree-of-freedom state is backlog (`RS1`).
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
    P --> V[one SceneRenderView]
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

- **What**: `DeviceDocument` (type id `device`) owns `std::unique_ptr<workcell::Device>` plus its own `kinematics::State` set up on the device's base frame. `WorkcellDocument` (type id `scene`) owns `std::unique_ptr<workcell::Workcell>` plus a `kinematics::State` set up on the workcell's world frame. Both derive `RoboticsDocument` and register their openers.
- **Why**: the two file formats already split the two concepts (`robotics-io-design.md` 2.2 / 2.3): a device **definition** and a workcell **instance set** have different ownership and different lifetimes. Registering them as document types — not as a mode flag inside one document — lets the shell's tab strip, the view registry and the command requirements talk about them by name (template 2.11, `appfw-document-model.md`).
- **Boundary**: a `device` document is *not* a one-object workcell: it has no world frame, no object tree and no other scene objects, and saving it writes a device package, never a scene package. Neither document copies the other's format rules; both ask the kit.

### 2.3 The robotics types stay owned by the robotics module (G13, G14)

- **What**: the documents own containers (`unique_ptr<Device>`, `unique_ptr<Workcell>`), and the objects inside them stay owned exactly as the module states: `Workcell` owns every `SceneObject`; `Device` owns its `DeviceData`, links and joints; the document owns the `kinematics::State` because a state is per-view session data, not per-definition.
- **Why**: `G13` — the modeling types keep identity and geometry in the module that defines them; a document that copied a link or a joint would create a second truth. `G14` — the state lives where its subject lives: a workcell or a standalone device poses independently, so each document owns one `State`, which is also what the module's API expects (`Device::getQ(state)`, `setQ(q, state)`).
- **Boundary**: the document holds no parallel frame tree, no copied joint list and no cached world transform; it re-asks `Frame::frameInWorld(frame, state)` when it needs a pose.

### 2.4 Both documents present one scene source to one view (G1, G7, G12)

- **What**: a plugin-private value `SceneSource` (`SceneSource.hpp`) carries what a view needs to draw a posed scene: a root frame, a borrowed list of top-level `SceneObject`s and a borrowed pointer to the document's one `kinematics::State`. The state is always present; only the root frame is null for a document with no content. `DeviceDocument` answers `{ device->baseFrame(), {device}, &state }`; `WorkcellDocument` answers `{ cell->worldFrame(), cell->objects(), &state }`. `SceneRenderView` consumes that value and is registered for both type ids.
- **Why**: the presentation work — pose walk, geometry, materials, picking, highlight, framing, camera — is identical for both documents. Two view classes would be two copies that drift the moment one gains a feature (`G7`); two real consumers exist today, so the shape is not speculative (`G8`).
- **Boundary**: `SceneSource` is plugin-private, not kit API and not framework API. A future third document type answers the same three facts instead of adding a second view.

### 2.5 The robotics-to-graphics conversion lives in the plugin (G2, G13)

- **What**: a plugin-private `sceneFromSource(const SceneSource&)` (`SceneBuild.hpp`) walks a `SceneSource` and produces a node tree plus two address tables: `objects[i] -> scene node`, and `geometry leaf -> (object index, link index, visual index)`. Poses come from `kinematics::Frame::frameInFrame` against the document's state - one transform node per object, per link and per visual; shapes become geometry through `graphics::geometryFromShape`; a visual's material is its inline material or the device library entry its `materialName()` names, converted once per source material.
- **Why**: `vn::Graphics` must not depend on `vn::robotics` (the layering is `base` <- `models`/`geom` <- `graphics` <- `appfw`, `G2`), and `vn::RoboticsCore` must not depend on `vn::Graphics` (`G13`: modelling stays modelling). The product plugin is the only image where both vocabularies meet, so it is the only correct owner of the walk.
- **Boundary**: the builder draws; it does not own or mutate the document, and it builds no `Scene` - the view attaches the returned tree to its own scene. A content change drops and rebuilds the whole scene in this round; incremental updates are a backlog item with a measured cost trigger (`RS7`).

### 2.6 The kit is the product's business, headless and published (G2, G10, G12)

- **What**: `robotstudio::Kit` (`kit/sdk/robotstudio/kit/`, implementation in `kit/src/`) holds:
  - reading and saving rules with a reason (`DeviceRead`, `WorkcellRead`, `readDeviceFile`, `readWorkcellFile`, `saveDeviceFile`, `saveWorkcellFile`) and the supported-extension lists the file parameters use;
  - scene-edit compositions: `addRigidObject`, `addRigidObjectFromFile`, `removeObject`, `renameObject`, `mountObject`, `applyHome`, `applyQ` and `setHome` (the home a scene package stores), each answering an `EditResult {ok, changed, reason}`;
  - the scene's third kind of object: `addCoordinate(cell, name, parent)` creates a coordinate - a reference frame the cell states on purpose, with no body and no attributes - and refuses an empty name, a taken one and a mount frame of another workcell (`2.42`);
  - creation: `deviceKinds()` / `findDeviceKind()` / `DeviceKindInfo` (the closed kind table a new device states its kind from) and `kBaseLinkName`;
  - definition edits: `addLink`, `renameLink`, `removeLink`, `setLinkParent`, `setJoint` (`jointSpec` is its read side), `setMetadata` and `setAdditionalParameters`, the material library's `addMaterial` / `removeMaterial` / `setMaterialColor` / `materialUseCount` / `assignVisualMaterial`, the body-geometry owner verbs (`add*` / `remove*` / `set*` over a link or a rigid object), and the scanner's `linkRole` / `pinholeSpec` / `linkOptics` / `setLinkRole` / `setPinhole` / `measurementParameters` / `setMeasurementParameters`; each edit answers a complete `DefinitionEdit {definition, changed, reason}` and never mutates the live definition (`2.16`, `2.18`, `2.20`, `2.37`, `2.45`, `2.46`);
  - the geometry vocabulary a surface creates a body from - `geometryTypes` / `GeometryTypeInfo` / `GeometrySource` / `GeometrySpec` / `buildShape` / `readShapeFile` / `geometrySize` / `geometryPlacement` - one table keyed by the model's own descriptor (`2.36`);
  - the chain walk (`deviceChain`, `carrierJoint`) and the read-only summaries the panels display (`deviceSummary`, `sceneSummary`).
  It links `vn::RoboticsCore`, `vn::RoboticsIO`, `vn::Models`, `vn::MeshIO` and `vn::Progress`, and no `vn::Appfw` or `vn::Graphics`; it is the product's one published package (`find_package(RobotStudio)` gives `robotstudio::Kit`, with `ROBOTSTUDIO_KIT_ABI_VERSION` in its global header). The two document headers stay plugin-private.
- **Why**: a content plugin is a `MODULE` that no other image can link (template 2.4), so an algorithm inside it would exist only through plugin registration and no suite could drive it without a window. A product library is one image, one ABI and a headless test seam.
- **Boundary**: the kit holds no document, no widget, no view and no registration; "which document is current" is the plugin's question. The kit does not enter `VineTargets` — it is a product package, not a framework module (template `C4`).

### 2.7 Save means what the file format stores (G4, G6)

- **What**: `DeviceDocument::save()` writes the definition through `DeviceIO::savePkg` to the recorded source; `WorkcellDocument::save()` writes through `WorkcellIO::savePkg`. Joint values in a **scene** are document content (the package stores home and current q, `robotics-io-design.md` 2.3 / 3.1.2), so posing a scene device dirties the scene and the save writes it. Joint values of a **standalone device** are not part of `.rsdev`, so posing a device document is view state: it refreshes the view, announces no content change and never dirties the definition. The teaching panel is a scene surface (3.8), so that is the document family's answer rather than a surface today.
- **Boundary**: the kit accepts only the product packages (`.rsdev` / `.rscell`); a loose `.vdev` / `.vcell` path is not a product door. `robotics::io` keeps its loose-XML seam (`WorkcellIO::loadXml` and `DeviceIO::parseDeviceXml`) for legacy content, but the kit does not expose it, and a save to any non-package path is refused.
- **The suffix names the subject**: a device file is `.rsdev` and a workcell file is `.rscell`; both are the same zip container, so `pkg` would name how the bytes are packed instead of what they hold (`G1`, `G12`).
- **Save as**: each document has ONE write path. `saveAs(source)` writes the package at `source` and records it on success; `save()` is `saveAs(source())`, so writing back and writing elsewhere cannot diverge. `saveExtensions()` answers `kit::deviceSaveExtensions()` / `kit::workcellSaveExtensions()` - the product package forms - which is the list the shell's save-as picker filters with and the list `saveDeviceFile()` / `saveWorkcellFile()` enforce (`appfw-document-model.md` 2.6). The kit gained those two lists so the suffix is stated once instead of in the writer and again in a picker.
- **Why**: a save that promises more than the format stores is the defect a user finds after closing. Making "what changed" equal "what a save writes" is one rule read in one place (`G4`), and it follows the formats instead of inventing a policy (`G6`).
- **Boundary**: dirty and close behaviour are the document's; no command and no panel decides them. The family
  overrides no `canClose()`: a dirty document is refused by the base rule, and that refusal is what asks the product's
  close question, which turns it into save / discard / cancel (`C10`, `F28`); the same question is asked once per
  unsaved document when the window closes (`F29`). Undo is not in this round.

### 2.8 A loaded document keeps the source and nothing else (G1, G4)

- **What**: the opener records `DocumentSource{u8"file", <path>}`; the document stores it and interprets it only in `save()` and in `reload_document`. No pristine copy of the loaded object is kept in memory: the file is the original.
- **Why**: a second copy is a second truth that is stale after a save (`G1`), and for a workcell it would be O(objects × geometry). MeshStudio's reload decision reached the same shape for the same reason (`meshstudio-reload.md`, `G10`).
- **Boundary**: a document opened from a non-file payload (a test fixture, a future in-memory copy) records no valid source, and `reload_document` answers `NotApplicable` for it.

### 2.9 Selection is view state addressed by object identity (G4, G11)

- **What**: `SceneRenderView` keeps the selected `raw_ptr<const SceneObject>` (and, when a leaf is picked, the link/visual pair inside it). The pick tool returns the graphics hit; the view translates it through the build's leaf table. A rebuild clears a selection whose object disappeared; `frame_selection` frames it.
- **Why**: selection is not saved, not dirty and not part of the document, so putting it on the document would make a view concern a content concern (`G4`); and the object pointer is the identity the workcell already has, so no second id space is introduced (`G1`).
- **Boundary**: the panels read the selection from the view, the view reads nothing from the panels. Multi-selection and gizmo editing are backlog (`RS2`).

### 2.10 Panels follow the current document; they own no state (G5, G11)

- **What**: eight dock panels, ids `robotstudio.dock.structure`, `robotstudio.dock.properties`, `robotstudio.dock.pose`, `robotstudio.dock.teaching`, `robotstudio.dock.links`, `robotstudio.dock.link_info`, `robotstudio.dock.materials` and `robotstudio.dock.info`, built on one plugin-private base `PanelBase`. The base owns the subscription shape: `DocumentManager::currentChanged`, the current document's `changed` and `poseChanged`, and the current view's `selectionChanged`. It resolves "the view that shows this document" through the window's document host on every event (`MainWindow::centralDocumentHost()`, then `CentralDocumentHost::findView(document)`, which answers the view built for THAT document - a question the command target cannot answer, because it names the view on screen now) and calls one of two hooks: `rebuild()` (another document, or new content - the panel may replace its widgets) and `onViewStateChanged()` (selection or pose moved - text and markers only).
- **Why**: a panel that cached a document copy or a snapshot of the tree would answer from a second truth (`G1`), and a panel that looked the document up on every paint would be an implicit refresh. One subscription shape shared by five panels keeps the panels honest and keeps the "which view shows this document" rule in one place (`G5`, `G11`).
- **Boundary**: the properties panel is read-only; it reports the document and the selection and no longer repeats a device's identity, which its own page edits (`2.45`). The object tree panel toggles visibility (view state) and selects a row; the pose panel places a scene object through the document verb (`2.44`); the teaching panel writes the state of a scene's device (2.11) and nothing else; the material panel states library edits (2.20), the device information panel states a definition's metadata and misc parameters (`2.45`), and the link information panel's Visual tab states one visual's material binding (2.21); the last three are read-only for a scene instance. No panel keeps a document pointer across a `currentChanged`, and none deletes widgets from a view-state hook (`C17`, `P8`).

### 2.11 The teaching panel poses a scene, and one save rule follows (G3, G6, G10)

- **What**: `RoboticsDocument::applyJointValues(device, q)` is the ONE pose write; the two documents decide what it means for their format: a scene commits one content change (its package stores joint values, 2.7), a standalone device fires `poseChanged` and stays clean. THE TEACHING PANEL IS A SCENE SURFACE: an `.rsdev` stores a definition and no joint values, so building a device never jogs it, and a device document states that reason instead of offering sliders (`3.8`). The panel writes at the END of a gesture - a release, an entry when its field is finished, a keyboard burst once, a step button once - and never per scroll (`2.30`). BETWEEN THOSE CLICKS THE PICTURE STILL FOLLOWS: a drag poses the device on every move through the preview arm, which re-poses the view and writes nothing, so the release is the one content change the gesture makes. END-EFFECTOR TEACHING IS THE SAME WRITE: the six pose rows (X, Y, Z, RX, RY, RZ) are stated in a chosen reference frame, `SerialKinematics::solveIK` answers the reachable configurations, and the one nearest the current state is written through `applyJointValues`; the group lists the solutions so another branch is one pick away. The home verbs are that pair read back: `Go Home` writes `MotionDevice::homeQ()` through `applyJointValues`, and `Set as Home` is the `set_home` command (`2.12`) because a stored home is content the scene package writes (`2.7`). A scene's write is content, so the view rebuilds; the panel's own `changed` refresh keeps the rows whose devices are unchanged and only rewrites their values (`C17`, `P8`). `SceneRenderView` answers the other arm, `poseChanged`, with `reposeScene(build, state)`: the build records every node whose pose comes from the state, so the refresh rewrites those transforms and draws one frame, with no geometry, no rebuild and no selection loss.
- **Why**: a robot tool that cannot pose a joint is a viewer, and the teaching panel is the surface that proves the state plumbing works before IK arrives. What each format stores is what decides the cost and the save rule, stated once in 2.7 rather than twice in the panel (`G3`, `G6`): a scene's per-gesture cost is one committed edit and one rebuild, not one per mouse move (`G10`).
- **Boundary**: no per-slider command and no slider-owned undo; a future `set_joint_values` command uses the same kit helper when a script consumer exists (`RS8`). A panel never writes the state directly - it asks the document, which is what keeps the dirty rule out of the panel. The device arm (`DeviceDocument::applyJointValues` -> `poseChanged` -> the view's re-pose) stays the document family's answer to what a joint write would mean for an `.rsdev`, covered by the document's own test; no product surface writes one, because teaching belongs to the scene.

### 2.12 Commands are the vocabulary; surfaces bind names (G4, G12)

- **What**: the product's commands are `open_device` and `open_scene` (each declares an `input:file` parameter with the extensions the kit lists), `reload_document` (both document types, reads the source), the creation verbs `create_device` (a `kind` choice from `kit::deviceKinds()`) and `create_scene`, the builder's edits `add_link`, `rename_link`, `remove_link`, `set_link_parent` and `set_joint` (a device document), and the scene's edits `add_rigid_object` (a mesh file plus an optional name and parent, read on a worker), `add_coordinate` (a name plus an optional parent: a reference frame with no body, `2.42`), `rename_object`, `mount_object`, `remove_object` and `set_home` (a scene document; the object or device defaults to the picture's selection), and the material library's `add_material`, `set_material_color`, `remove_material` and `assign_visual_material` (a device document; RGBA channels are 0..255). Save and close stay the shell's commands, because they act on whatever `Document` the dispatch resolved: the Edit tab's Document group binds `reload_document` only, and the product offers the write on its Backstage Save page (`2.32`, `2.40`), because only its own document types declare a save format.
- **Why**: a command name is the identity a ribbon button, a Backstage item and a future script all read; a product-owned "save" would be a second policy over `Document::save()` (`G1`).
- **Boundary**: the declared parameter set is the only GRAMMAR; the product registers ONE input form
  (`ProductInputForm`, `2.43`) for the commands whose values name an object of the open document - it adds that
  document's names to the declaration's rows and nothing else (`appfw-command-arguments.md` F17) - while a command
  with no form keeps the generated dialog. A command that needs a selection declares `needs_view` and answers `NotApplicable` in a host without one. A NEW document starts through `DocumentManager::create`, never through an `open` payload (`2.23`, `2.24`).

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

### 2.16 A definition edit builds a new definition and installs it (G1, G3, G10, G11)

- **What**: every definition edit (`addLink`, `renameLink`, `removeLink`, `setLinkParent`, `setJoint`, `setMetadata`, `setAdditionalParameters`, the material verbs and `assignVisualMaterial`) deep-clones the current `DeviceData` through one private draft, validates its own rules and returns a complete `DefinitionEdit { definition, changed, reason }`; `DeviceDocument::installDefinition(data)` is the ONE place that hands it to `Device::init()`, sets the state up again at the base frame and calls `commitChange()` once. A refusal returns before anything is installed; an edit that states what is already there answers `changed == false` and installs nothing.
- **Why**: `DeviceData` is immutable once `init()` owns it (2.3), and `initDevice()` validates the whole graph before it commits; producing the new definition first is what keeps a half-edited device from ever existing and keeps user-caused failures out of `init()`'s exceptions (`N7`). One install path is also what makes "what the view shows" and "what a save writes" the same fact (2.7).
- **Pose**: the state was set up on the OLD joint frames, so the install sets it up again at the base frame and carries the pose of every joint that still exists **by name**, clamped to that joint's new limits; a newly added joint starts at zero. Renaming a link, changing a limit or moving a joint therefore does not throw the picture back to zero - the reference builder's "an edit survives a rebuild" rule (`G3`, `G10`).
- **Boundary**: the kit never mutates the live definition and never announces; the document owns install, the pose restore and the single broadcast (`C9`). Re-wiring a link's parent is not a leaf append and is still backlog (`RS1`).

### 2.17 The builder's surfaces read a device and a link; a discrete verb is a command, a live field writes the document (G1, G4, G12)

- **What**: the panels are named after what they show (`SceneObjectTreePanel`, `SceneObjectInfoPanel`, `SceneObjectPosePanel`, `TeachingPanel`, `LinkListPanel`, `LinkInfoPanel`, `MaterialListPanel`), and the builder surfaces ask one resolver on `PanelBase`: `builderDevice()` (a device document's own definition, else the picture's selected device) and `builderLink(device)` (the picked link, else the base link). A row click is forwarded as a view selection. The link list states links, one row each, with the joint that carries a link as its nesting edge (`3.13`), and it carries the reference builder's context actions (Add link, Remove link), while the link information panel carries its own editable fields (link name; joint axis, limits and pose; every geometry field, and the Visual tab's material binding, 2.21); the joint's kind and its parent link are stated there as disabled choices, because creation fixes both.
- **Why**: the reference tool names its device-builder panels `VLinkListPanel` / `VLinkInfoPanel` and speaks of devices, links and joints; a `Robot*Panel` prefix names the product on every class instead of naming the subject (`G12`), and the mechanical suite shows the cost - two products' private headers must not share a file name. One selection rule shared by the list, the picture and the information panel is what keeps them naming the same link (`G1`).
- **Boundary**: a panel never mutates a definition itself, and which seam it writes through is decided by the edit's own shape. A DISCRETE verb - one a user asks for once - is a command, dispatched with the values on screen (`PanelBase::runEdit`): `add_link` / `remove_link` / `rename_link` / `set_joint` / `assign_visual_material`, and the object tree panel's `add_rigid_object` / `rename_object` / `mount_object` / `remove_object` (2.19). A LIVE FIELD - one that applies as soon as it is finished - writes the document verb that owns the edit (`RoboticsDocument::setVisual` / `setCollision` / `addVisual` / `removeVisual`), because a parameter edit must answer at once and its grammar is a built shape, which a command line cannot state (`2.34`, `2.37`); a live field that must read a file still travels as the command that owns the worker read. Those are not two rules: every seam ends in the same document verb, and the command is only the read in front of it (`C8`). No panel keeps a document or device pointer of its own; `builderDevice()` / `builderLink()` are the only path.
- **After a create the picture shows what was made**: the create verbs share two helpers and one cast -
  `selectCreatedObject()` (a scene object, resolved by name in the workcell AFTER the edit), `selectLink()` and
  `selectDevice()` (a definition's new link, or the device a removal leaves), and `sceneViewOf()`, which answers "does
  this dispatch have a picture" once. `add_link` also reads its default parent through `selectedLinkOf()`, the rule that
  answers "which link does an argument leave out", so a selection has one implementation (`G1`, `G5`).

### 2.18 A link edit follows the reference builder's rules (G4, G10, G11)

- **What**: `removeLink` refuses the base link and a link that still has child links; `renameLink` refuses an empty or taken name and leaves the joint names alone (a frame name is independent of its link); `setJoint` edits one joint's axis, travel and dynamic limits and fixed transform (offset in millimetres, rotation in degrees, extrinsic XYZ), refuses a zero axis and refuses a joint with more than one degree of freedom, because one axis/limit pair cannot state several (`JointSpec`). A LIMIT PAIR STATED BACKWARDS IS STORED ORDERED: `[-10, 10]` and `[10, -10]` are one interval, and since `lower >= upper` is the model's unbounded sentinel (`DofInfo::isBounded`), storing the second as given would silently turn a stated travel range into none (`C31`, `D11`). The joint's **type** is stated once, when the link is created (`3.15`), and is not editable afterwards - the reference builder shows that combo disabled.
- **Why**: these are the rules the reference builder enforces, and they are what keeps a definition a single connected chain with unique link names (`G4`). Stating them in the kit means neither a command nor a future panel can invent a different answer (`G1`, `G6`).
- **Boundary**: the kit refuses; the command shows the sentence; a multi-degree-of-freedom joint stays read-only in the form rather than being rewritten by a spec that cannot describe it (`G10`). The form writes back only a field group the user changed, so an untouched limit keeps the definition's exact value instead of the value its field rounds to (`2.31`).

### 2.19 A scene edit is a kit composition; a structure edit rebuilds the state (G1, G10, G11)

- **What**: the scene verbs are the kit's - `addRigidObject`, `addRigidObjectFromFile`, `removeObject`, `renameObject`, `mountObject`, plus `readRigidObject` (the read separated so a command can run it on a worker) - and each answers `EditResult`. `WorkcellDocument` has the two document-side entries: `applyContentEdit` (a rename: commit once when the workcell changed) and `applyStructureEdit` (add, remove, mount: capture every motion device's q, run the edit, set the state up again on the world frame, restore each surviving device's q by name, then commit once).
- **Why**: a scene's `State` maps joint frames to offsets, so removing a device leaves keys naming freed frames; a later joint at a reused address would read the removed joint's offset (`P10`). Rebuilding is the only answer that stays true however the tree changed, and restoring the pose by name is the scene counterpart of 2.16's install rule (`G1`, `G11`).
- **Boundary**: a rename changes no joint, so it does not rebuild the state - rebuilding would also lose the pose, because the restore key is the name the rename just changed. The workcell's own rules (unique names, no cycle) stay `Workcell`'s; the kit adds `changed` and the sentence (`C12`).

### 2.20 A material edit copies the shared material and rebinds its visuals (G1, G10, G11)

- **What**: `kit::addMaterial` / `removeMaterial` / `setMaterialColor` edit the device's named library through the same `Draft` as every other definition edit, and `kit::materialUseCount` answers how many link visuals reference an entry. Removing an entry a visual references is refused (the sentence names the link); recolouring copies the `ColorMaterial` into a new object and rebinds every visual that referenced the old one; `MaterialListPanel` lists the library, the usage count, a colour swatch and the Add / Apply colour / Remove verbs.
- **Why**: `DeviceData::clone()` copies the material `intrusive_ptr`, so the cloned definition and the live one SHARE each material object. Mutating it in place would change the live device with no commit and leave the two definitions aliasing one value. Copying the object and rebinding the references keeps "the installed definition is the whole truth" true for a material too (`P11`, `G10`). One usage predicate serves both the refusal and the panel's count, so they cannot disagree (`G1`). The no-op comparison is at the 8-bit precision the form states: the panel quantizes a float package colour into its fields, and applying them unchanged must not dirty the document.
- **Boundary**: assignment - which material a link's visual draws - is not this edit: it changes a visual, not the library, so it is `assignVisualMaterial` (2.21) and the two edits stay apart (`G1`). A non-colour material is read-only in the form, because one RGBA value cannot state a Phong or PBR surface (`P12`). Material edits act on a device document; a scene instance has no definition to install, so the panel shows the selected device's library read-only.

### 2.21 A visual assignment writes both halves a visual states (G1, G4)

- **What**: `kit::assignVisualMaterial(device, link_name, visual_index, material_name)` binds ONE visual of one link to a library entry: it writes `Visual::materialName()` and `Visual::material()` from the entry, refuses an unknown link, an index outside the link's list, an empty name and an entry that carries no material object, and answers `changed == false` only when the visual already names AND resolves to that entry. `LinkInfoPanel`'s Visual tab lists the shown link's visuals (index, shape, material), offers the library in a combo, and dispatches `assign_visual_material` for the selected row.
- **Why**: a package round-trips the NAME and a draw uses the OBJECT, so an edit that wrote one half would leave the installed definition disagreeing with itself - the next save or rebuild would surface the other half (`G1`, `G4`). Per visual, not per link: the reference builder assigns per visual, and a definition whose visuals share a material is a property of that definition, not a rule the edit may assume (`G8`). The no-op rule is "both halves settled", because a visual that names the entry but resolved nothing is exactly the partially built definition this edit exists to repair.
- **Boundary**: the library is not edited here (2.20), and the visual's shape and transform are not edited at all - the Vine model exposes no edit surface for them today, so the tab does not invent one (`G8`, `G13`). Only a device document may assign; a scene instance shows the visual table read-only, the same rule as the material list.

### 2.22 A re-parented link moves with its carrier joint (G1, G4, G10)

- **What**: `kit::setLinkParent(device, link_name, parent_name)` re-points the joint that carries the link at another parent link. It refuses the base link (no carrier), an unknown link or parent, an empty name, and a parent that is the link itself or one of its descendants (a cycle), and answers `changed == false` for the parent the joint already names. The link information form's parent row offers the device's links and dispatches `set_link_parent`; it is disabled for the base link.
- **Why**: a link's parent IS the parent side of its carrier joint, and the definition has no second place that names it, so re-pointing that one reference is the whole edit (`G1`); the joint object, its name, axis and limits survive. The placement numbers are read in the PARENT LINK's frame (`JointSpec`), so the subtree moves with the joint - keeping a world pose would need a pose the definition does not carry (`G4`, `N11`). The cycle rule must live in the kit: `Device::init()` refuses a cyclic graph with an exception, which is the validation of last resort, not the sentence an edit owes (`G10`).
- **Boundary**: the combo lists every link and lets the kit refuse the impossible ones, so "what may be a parent" has one answer; the joint's placement is not recomposed and the link's geometry, name and children are untouched.

### 2.23 A new device states its kind from one catalogue (G1, G4, G9)

- **What**: `kit::deviceKinds()` is the closed set of device kinds the product can build - one row per kind carrying the id a surface and a script spell, the `DeviceKind` the produced definition stores, and the factory that builds it (`DeviceKindInfo`). `findDeviceKind(id)` is the one lookup. The `device` type declares `kind` as its creation choice (a `Choice` with those ids, `manipulator` by default) and its factory resolves the row and builds the definition; `create_device` declares the same set, and the New menu reads the same table.
- **Why**: the kind is what the definition IS (`<device kind>`, round-tripped by `DeviceIO`), so it is a creation-time fact, not a later edit - the reference builder offers the kinds and refuses an unsupported stored kind on open (`G1`, `G4`). The kind list must have one home: the factory, the command's choices and the menu would otherwise be three copies that drift when a kind is added (`G9`).
- **Boundary**: a kind the product cannot build is ABSENT from the catalogue rather than offered and refused later: a TOOL has no consumer, while the scanner is a row of its own whose factory builds a `Scanner` over a `ScannerData` with one base link (`2.46`). The kit carries no UI text (it links neither Appfw nor Qt), so the titles are the surface's, pinned by `EveryDeviceKindHasAWordAndOnlyBuildableKindsAreOffered`.

### 2.24 A new scene is an empty workcell (G1, G3)

- **What**: the `scene` type has a create factory that builds a named, empty `Workcell` and a `WorkcellDocument` with no source; it declares no creation choice. `create_scene` is the command a New entry binds.
- **Why**: a scene is the OTHER document type - the workcell devices and rigid objects are assembled into (`2.2`) - and it grows through its own edits (`2.19`), so there is nothing to ask at creation (`G3`). Without a factory the shell answered "can only be opened from a payload", which left the New surface unable to make the second document at all (`G1`).
- **Boundary**: the new scene has no source, so a save must choose one (the shell's save-as path); it is named so a package save has a name to write. Its name is not a creation parameter until a consumer asks for one (`G8`).

### 2.25 One chain walk, and the model's own base link (G1, G5, G12)

- **What**: `kit::deviceChain(device)` is the ONE walk of a device's kinematic chain: one `ChainLink` per link, in the order a tree renders it (the base link first, then each link's subtree before its next sibling), carrying the link's index, its parent's index and the joint that carries it. `kit::carrierJoint(device, link)` is the single-link form of the same relation. The link list (`F12`) and the scene tree's device half (`F5`) both build their rows from that one walk, and the link information panel and the commands that name a carrier joint ask `kit::carrierJoint`.
- **Why**: the chain is the definition's structure, and before this batch four surfaces derived it themselves - two recursive walks in the two panels, a base-link scan (`has_parent`) in each, and two carrier-joint scans (the link information panel and the command support). The walk was the same fact spelled four ways, so the builder's list and the scene tree could disagree about nesting the moment one learned about a case the other did not (`G1`). The kit is where it belongs: the chain is what the DEFINITION is, not what a widget draws (`G12`), and the headless suite can then pin the order and the carrier without a window (`G11`).
- **The model answers its own base link**: `Device::baseLink()` already existed and had no consumer, while both panels re-derived it by scanning joints for "a link no joint carries". The walk asks the model, so the definition of *base* is stated once (`G1`); a second scan is exactly how a device with a second root would have surfaced as a wrong row instead of a refusal by `Device::init()`.
- **Boundary**: the walk answers structure, not presentation - it carries indices and pointers, no strings and no widget: each surface still decides its columns (counts, kind text, check boxes). It borrows the device, so a definition edit is followed by reading the chain again; a surface that needs one carrier does not build the whole chain (`carrierJoint`).

### 2.26 A panel's subject is the document, so the window opens with them hidden (G4, G7, G14)

- **What**: every product panel is docked and then collapsed at start (`installPanels()`), and the product's own View
  page (`robotstudio.tab.view`, `2.39`) carries the toggles built with `DockPanelToggles` (`appfw-dock-panels.md`
  2.6) - one checked toggle per panel, checked while the panel is on screen, labelled with the panel's title and
  showing the panel's own picture (`DockPanel::setIcon()`; the eight paths are `PanelIcons.hpp`). THE TOGGLES ARE GROUPED
  BY WHAT THE PANEL SHOWS (`PanelGroups`): `Document` (Properties), `Device` (Link List, Link Information,
  Materials, Device Information) and `Scene` (Scene Object Tree, Teaching, Pose) - a group names its entries' subject
  (`2.32`, `2.41`), and a subject with no panel gets no group. Closing a panel with its X hides it too, and the toggle follows, so a panel is
  never lost. Neither the product's editing tab nor the shell's render page carries a group (`2.32`, `2.39`).
- **The default side states the panel's job**: the two LIST surfaces - the scene object tree and the link list - dock
  on the LEFT, and every fact or edit surface - Properties, Link Information, Materials, Teaching, Pose, Device
  Information - docks on the RIGHT.
  A list is what a user picks FROM; the surfaces beside it are what a pick is shown IN. `installPanel()` takes the
  area as an argument, so a panel's side is stated at the one place the panel is named, not by a second table.
- **Why**: the panels are surfaces OF a document (2.10). With none open each of them shows the same sentence as the others ("no current document"), which is eight empty docks taking the picture's width - the one thing a start has no document for. The start state is therefore the hidden one, and the way back is asked for by name (`G7`: the window does not guess which panel the user wants next).
- **Boundary**: the panels are still installed and still follow the document while hidden, so opening one shows the current document immediately; nothing here filters which panels a document type has (that stays the panel's own `rebuild()` rule), and the grouping is the panel's SUBJECT, never its document type: five of the eight panels show content for a device document AND a scene (Properties, Link List, Link Information, Materials, Device Information), while the object tree, Teaching and Pose are the scene's alone, so a type-based split would be a surface table (`D17`) the panels do not hold. The start state is the PRODUCT's statement (`appfw-dock-panels.md` 3.8), not a framework default, so another product keeps its panels visible.

### 2.27 A document type owns its format rules; the product's type set is one list (G1, G5, G9, G12)

- **What**: `RoboticsDocument` is the family both document types derive, and it owns what every one of them has
  whatever its format: the display name, the registered type id, the `State` that poses its scene, and the ONE
  save/reload contract. `save()` is `saveAs(source())`; `saveAs()` calls the type's `writeSource()` and records the
  source only when the format wrote; `saveExtensions()` returns the type's `saveFormat()`; `reload()` re-reads the
  source through the type's own kit reader and adopts it. `DeviceDocument` and `WorkcellDocument` implement those three
  hooks, and nothing repeats identity or saving. `kRoboticsDocumentTypeIds` (`RoboticsDocumentTypes.hpp`) is the one
  list of registered types: the view registers its factory for every entry, and `reload_document` declares that it acts
  on every entry.
- **Why**: before this batch the two documents spelled `typeId`, `title`, `save`, `saveAs` and `saveExtensions` twice,
  and `reload_document` tested `device` then `scene`, one branch per type. A command that must learn every type is the
  dependency `G9` forbids: a third type would have had to edit a command before it could be reloaded at all. Where a
  rule is the format's, it belongs to the type that owns the format (`G5`, `G12`); where the fact is the family's - a
  name, a type id, the state, "recording the source is a save-as" - it belongs to the family and is stated once
  (`G1`, `G6`).
- **Boundary**: the list is identity only. Type registration stays explicit in
  `installRobotStudioDocumentTypes()`, because each type states its own display name, creation declaration and factory
  - three answers that are not the same for two types. Opening a file stays a command-layer recipe
  (`OpenRobotFile.hpp`) rather than a type table, because it needs the command's progress, cancellation and failure
  words, which belong to the command, not to the document.
- **The vocabulary says what each type is**: shared infrastructure is named by its subject, not by "Robot" (which
  reads as one arm): `RoboticsDocument` (the family), `WorkcellDocument` (one workcell), `DocumentOpeners` /
  `DocumentPayloads` (how a document is built), and `SceneSource` / `SceneBuild` / `sceneFromSource()` /
  `reposeScene()` / `SceneRenderView` (what the view consumes). `Robot` survives only in the product's identity
  (`RobotStudio*` installs, plugin, ribbon, Backstage), and the reload command is `ReloadRoboticsDocumentCommand`
  because it acts on the family.

### 2.28 A read-only fact is one row shape, and a widget states its own contract (G1, G4, G6, G12)

- **What**: `FactRow` (`FactRow.hpp`) is the product's one definition of the caption/value pair a fact panel is made
  of: `addFactRow()` creates it hidden, `showFact()` shows it with a fact or hides it when the fact is empty,
  `hideFacts()` clears a panel, and `findFact()` maps an English caption to its row so a test seam works in every
  language. `SceneObjectInfoPanel` and `LinkInfoPanel` are built from it; neither keeps its own copy of the hide/show
  rule or its own caption lookup.
- **Why**: the two fact panels had grown identical `Field`-to-label machinery (`FieldLabels`, `hideAll`, three
  `setField` overloads, a translated-caption `find`) plus the same two test seams. Two copies of "hide a row that
  carries nothing, never delete it" are two answers to one question, and the copy that changes last is the one a user
  sees (`G1`, `G6`).
- **Boundary**: the helper owns the ROW, not the vocabulary: each panel keeps its own `Field` enum and `captionOf()`
  switch, because those are the facts that panel reports on. A widget with its own contract gets its own header: the
  link panel's one shared input is `PlacementEdit.hpp` (the six X/Y/Z + roll/pitch/yaw boxes), and every other field
  belongs to the page it sits on (`G12`); the string spellings (`productText`, `commandText`, `jointKindText`, and
  later `deviceKindText`) moved out of `PanelBase` into `ProductText.hpp`, so the panel base is the
  follow/resolve/run plumbing and nothing else. A widget gets no new base class: it needs none (`G8`).
- **The state is asked of its owner**: `LinkInfoPanel` reads the current joint value from `RoboticsDocument::state()`,
  not by walking a `SceneSource` to reach the same state (`G1`).

### 2.29 A joint value is stated in one unit, on two surfaces (G1, G4, G6, G10)

- **What**: `JointUnits.hpp` is the product's one unit vocabulary: `UnitSpec` (`scale`, `suffix`, `decimals`) with
  `toDisplay()` / `toModel()` / `text()`, and `jointUnits(DofType)` answering degrees for a revolute degree of freedom and
  millimetres for a prismatic one. Every surface that states a joint value reads it: the teaching row's limits and its
  number, the Joint page's `Limits` and `Current value` rows, and the Joint page's own limit fields (its placement fields stay
  millimetres and degrees, because a placement is geometric whatever the joint moves about). `JointSlider` states ONE
  degree of freedom on TWO surfaces - a ten-thousand-step slider a hand moves, and a number field carrying the unit's
  suffix and three decimals that an exact, scripted or measured value is typed into - over a `−`/`+` step of one display
  unit on either side of the groove, the field after them as the row's readout, and the two limits above the groove's
  ends as secondary notes.
- **Why**: the window used to state one joint twice (`[-3.14, 3.14]` in the teaching row and the Joint page, `-180 / 180`
  in the form directly below it), and the teaching number showed three decimals its slider could not reach with no way to
  enter an exact value: a 20 m slide's step is two millimetres (`G10`). One helper means the next unit changes one
  function and no surface scales a number itself (`G1`, `G6`), and the exact entry lives where it belongs - a field -
  while the slider stays the coarse surface (`G8`: no units picker yet, `D10`).
- **Boundary**: `UnitSpec` is display only - the model keeps radians and millimetres, so `applyJointValues`, `JointSpec`
  and every kit call are unchanged. The test seam `setJointValue()` takes the MODEL's value, because it stands for the
  state a user produces, not for the text a field shows.

### 2.30 A numeric control edits only a gesture aimed at it, and a drag poses live while the release is the one write (G10, G11)

- **What**: `WheelGuard` swallows a wheel event over a numeric control - always for a slider, and for a spin box that does
  not hold the focus - and each panel installs it once on every such control, so scrolling a dock never changes a pose or
  a limit draft. `JointSlider` states a gesture twice: a DRAG fires `on_preview` on every move, which the panel turns into
  `applyJointValues(..., JointWrite::Preview)` - the state moves and the view re-poses the nodes it already built, the
  document writes nothing - and the RELEASE fires `on_commit` once as a `Commit`, which is the content change a scene's
  format stores. An entry writes when its field is finished (`setKeyboardTracking(false)`), a step click once, and a
  keyboard step through a short single-shot timer, so a held arrow key writes once per burst. A write the document
  refuses is reported through `PanelBase::report()` - the one user-I/O path a panel's refusals already use - and the rows
  re-sync; a refused preview says nothing, because the release states the same write.
- **Why**: a scroll through the teaching dock used to pose the robot, and one through the link form changed a limit a
  later Apply wrote; a key repeat wrote once per repeat, and every content write is one save-worthy edit and one full
  scene rebuild (`G10`, `2.7`). A drag that only wrote on release left the picture still while the hand moved, which is
  the feedback the surface exists for - so the drag poses live through the arm that costs a re-pose, and the expensive
  answer stays once per gesture (`G10`, `G14`: the per-frame path is the one that may reshape the write). A refused
  write was logged and left the row standing for a value the document did not hold (`G11`).
- **Boundary**: the row fires a value and the panel decides what a write means (`commitJoint()` / `previewJoint()` ask
  the document, 2.11); a definition edit still travels as a command (`C8`). The timer belongs to the row because the
  widget is what knows a gesture ended; the panel never parses events. An END-EFFECTOR row does not preview: its value is
  a target pose that has to be SOLVED, and solving per move would let one drag jump between branches.

### 2.31 A refresh states its subject, and its reason decides what it may rewrite (G3, G5, G11)

- **What**: `LinkInfoPanel` resolves a `Subject` - device pointer, link name, editability - on every refresh and compares
  it with the one on screen. A DIFFERENT SUBJECT fills the fields (`applyNameBaseline` / `LinkInfoJointPage::stateFields`
  with `keep_edits == false`); A CONTENT CHANGE moves the baselines under the drafts (the same calls with `keep_edits`,
  which keep every field the user changed and overwrite the ones still holding the old baseline); A VIEW-STATE CHANGE
  rewrites facts only. The fields write back only the group the user changed, so
  an untouched limit keeps the definition's exact value rather than its field's rounding, and a limit pair stated
  backwards is ordered by the kit (`2.18`). The teaching panel reads each row's range from the joint it is walking
  (`joint->dofInfos()`, `isBounded()`) instead of a second bounds list, scrolls its rows because a workcell may hold
  several devices, says "no motion device" and "no movable joint" as two different facts, and offers no Joint page for a
  link that hangs on no joint.
- **Why**: a pose signal used to reseed the whole form, so a name or a pose the user had typed was lost when another
  surface committed an edit (`G3`, `G5`); an Apply rewrote every component from the fields' rounding, and an inverted
  interval silently became "unbounded". Reading bounds from a second list made the panel's Q order and the kinematics'
  order two answers to one question, and a device whose joints are all fixed was reported as no device at all (`G1`,
  `G11`).
- **Boundary**: the subject is a RESOLUTION, not state - it holds the device, the link's name and the editability, never a
  document or a widget pointer kept across a change (`2.10`, `C17`). The form still holds no model (`C8`), and a
  "keep the draft" rebase never turns a refusal into an accepted edit: a refused commit reseeds.

### 2.32 The ribbon edits an open document; the Backstage decides which one exists (G1, G12)

- **What**: the Edit tab states what can be done to a document that is ALREADY open - `Document` (reload from its
  source), `Link` (create a link) and `Object` (import a device or a rigid object, `2.38`) - and nothing else: the panels
  group is the window's arrangement and lives on the product's own View page (`2.26`, `2.39`). The page is titled
  `Edit` (编辑) because its subject is the open document and not the product - the window's title already names the
  application (`G12`), and it is the word MeshStudio's editing page uses for the same subject (`G6`). Creating a
  document (`create_device` with the kind its entry names, `create_scene`) and opening one (`open_device`,
  `open_scene`) are Backstage pages, ordered by their ROLE (`New` before `Open`), not by an index.
- **Why**: New and Open answer WHICH document exists and where it lives, and Save writes it out; the tab's verbs
  answer what happens INSIDE one. On one surface a click's subject is ambiguous - does this button act on the open
  document, or replace it - and the file surface is what says so. The roles also order the pages without the product
  stating a position, so a second product's page lands beside it by rule (`G1`, `G12`).
- **Boundary**: every entry is a command binding and carries no logic (`C8`); a page or group whose entries the
  policy hides is not added (`2.8`). WHICH commands earn an entry at all is `2.40`'s rule: a surface states the entries
  its subject needs, not the registered command list. A surface never restates WHICH DOCUMENT TYPES a command applies
  to: the entry asks the framework, which disables it and appends the refusal to the tooltip
  (`CommandRequirements::document_types`). What a surface DOES state is how much room a refusal deserves (`2.41`): a
  refusal about WHICH document is open - none, or another type - leaves the page under the `Hide` policy, while a
  refusal the moment can remove keeps its entry greyed with its reason (`R9`). A per-type table on the surface is the
  rejected shape, and so is a tab per type (`D17`). SAVING HAS ITS PAGE AND THE PROMISE IS THIS PRODUCT'S:
  `save_document` / `save_document_as` are the shell's commands - they act on whatever document the dispatch resolved -
  but only a document type says whether it can be written at all (MeshStudio's model declares no save format,
  `meshstudio.md` 9), so the page that offers a write belongs to the product whose types can keep that promise. The
  new `BackstagePageRole::Save` orders it after Open without a position being stated (`appfw-backstage.md` 2.9), so the
  file surface reads New → Open → Save however the plugins load.

### 2.33 A link and a rigid object share the BODY, not their identity; one command, two answers (G1, G4, G10, G13)

- **What**: three layers, one subject each.
  1. **The geometry rule** (`kit/GeometryEdit.hpp`): a geometry is a `Shape` plus a `GeometryPlacement` - offset in
     millimetres and an extrinsic-XYZ rotation in degrees, the convention `JointSpec` states. `GeometryTypeInfo` is the
     create vocabulary: one row per kind this build can make, keyed by the model's own `vn::Type` descriptor
     (`vn::models::Box::desc()`, ...), carrying the stable token, the dimensions it reads, its file filters and a
     factory. `addCollisionBody(IRigidBody&, shape, placement)` / `addVisualBody(...)` and their remove pair append to
     one of the body's two lists; `geometryTypeOfShape()` / `geometrySize()` / `geometryPlacement()` are the read half.
     The rule knows no link, object, device or document - only a body.
  2. **The owner wrappers** (kit): `addLinkCollision` / `addLinkVisual` / `removeLinkCollision` / `removeLinkVisual` (a
     device DEFINITION: clone, resolve the link, call the body rule, answer the new definition) and
     `addObjectCollision` / `addObjectVisual` / `removeObjectCollision` / `removeObjectVisual` (a scene WORKCELL: resolve
     a `RigidObject`, call the body rule, answer the content change; a device name is refused because a device's link
     bodies are its definition's). A shape arrives already built, so a definition clone never pays for a file read.
  3. **The commands** (`add_collision` / `remove_collision` / `add_visual` / `remove_visual`): each pair is ONE command
     declared for BOTH document types (`kRoboticsDocumentTypeIds`). It states `owner` (a link name in a device, a scene
     object name in a scene; empty means the picture's selection) and the geometry - `shape` names a row, a primitive
     reads `size`, a mesh reads `input` - and calls the family's two virtuals, which `DeviceDocument` and
     `WorkcellDocument` implement.
- **Why**: A LINK IS A RIGID BODY WORKCELL-WISE, NOT SCENE-WISE. Both ARE `vn::robotics::workcell::IRigidBody` (the
  model's `Link` and `RigidObject`): each owns the same pair of geometry lists (visuals + collisions), so the body and
  the edit OF a body have one home - `IRigidBody` for the body itself, `GeometryEdit.hpp` for its geometry (`G13`:
  geometry belongs to the geometry side). Their identity and lifetime are not shared: a link is a member of a device
  DEFINITION and hangs in a kinematic chain - the model deliberately keeps it out of `SceneObject` - while a rigid
  object is a scene INSTANCE mounted in the workcell tree. Unifying the owners would have to invent one parent relation
  and one lifetime for two different facts (`G14`), which is why the shared type is the `IRigidBody` seam, not `Link` /
  `RigidObject`.
- **WHY ONE COMMAND PAIR PER SLOT IS RIGHT HERE, AND WHY IT DOES NOT BRANCH**: the two documents share one family in one
  module, and the family already answers type-specific edits without the caller naming a type (`reload()`,
  `applyJointValues()`). A geometry command is the same shape: the FAMILY decides what "add a geometry to this owner"
  means for its own content (`C27`, `G9`), and the command never inspects a type. A command that did inspect the type
  would be the rejected option (`D18`). The `owner` parameter is honest because its vocabulary is the CURRENT document's,
  which the framework already says through `document_types`; and the family, not the command, refuses an owner its
  content cannot edit (a device name in a scene, a link name in a device) with the sentence that says why.
- **THE COMMON SEAM IS A PURE INTERFACE, NOT A BASE CLASS, AND IT IS LANDED**: both types carry a name, a base frame
  and their geometry, which is tempting as a parent. A parent over `vn::Object` is not available: `SceneObject` already
  derives `vn::Object` (one `getType()` per class, the metatype model `obj_cast` relies on), so a second `Object` base
  under `Link` would make a diamond with two subobjects and an ambiguous metatype - and virtual inheritance would change
  layout, ABI and the macro's assumptions (`G10`, `D19`). The landed shape is `workcell/IRigidBody.hpp`: a pure
  header-only interface with no `Object` base and no state, declaring `visuals()` / `setVisuals()` and `collisions()` /
  `setCollisions()`, implemented by `Link` and by `RigidObject` beside their own class; each owner stores its two lists,
  and the `RigidBody` value type and the owners' `body()` accessor are deleted, so there is one way to reach geometry,
  not two. It unifies READING and EDITING a body, never identity, lifetime or the parent relation - exactly what the two
  documents still answer differently. Its first consumers are the kit's body verbs (`addCollisionBody` /
  `addVisualBody` / their removals take an `IRigidBody&`), `SceneBuild`'s visual walk and the panels' fact rows; the
  base-frame accessor a posed-body consumer needs joins with `RS5`'s collision query (`G8`: today every caller holds the
  concrete owner and reads `FramedObject::baseFrame()` itself). The cost is the one a second polymorphic base always
  pays: `Link` and `RigidObject` each gain a vtable pointer, so the class layout moves in one batch (`G10`).
- **Boundary**: the kit does not decide the body's presentation - a surface names the shape and formats the numbers - and
  it never edits a visual's material. Editing an EXISTING geometry's shape or placement is not this edit; it stays
  `RS1`. A surface that lists a scene object's geometries (an object panel's Geometry section) is `RS18`; the verbs it
  will dispatch already exist.
- **THE TRANSACTION AND THE VOCABULARY HAVE ONE HOME EACH**: the family's verbs are the OWNER half only. A device
  document applies the edit through `DeviceDocument::applyDefinitionEdit()` - the counterpart of the scene's
  `applyContentEdit()`: the kit call runs against the definition the document holds, a refusal answers the kit's
  sentence, a no-op installs nothing, and a change goes through `installDefinition()` (`2.16`) - and a scene document
  through `applyContentEdit()`. So the command layer keeps ONE kit-result mapping (`commands/EditSupport.hpp`) for every
  edit command, and the two add commands keep ONE argument-to-geometry implementation
  (`commands/GeometrySupport.cpp`'s `addGeometryFromArguments()`), so the visual and collision slots cannot answer a
  read or a refusal differently (`G1`, `G6`). The kinds themselves are `2.36`'s table; the translated word a surface
  shows (`Box`) is the surface's own text and is not the token.

### 2.34 A panel keeps nothing above its pages, its arrangement in a `.ui` file, and shares a widget only where the meaning is identical (G1, G3, G5, G8, G12)

- **What**: `LinkInfoPanel` is ONE tab widget with five pages - `Basic`, `Joint`, `Visual`, `Collision`, and `Optics`
  (the last built in code and shown only for a scanner definition, `2.46`) - and the rest of the arrangement is
  `panels/LinkInfoPanel.ui`. Nothing sits above the pages, so every fact and every field has a page that
  names it. `Basic` states what a link IS: its name (the `rename_link` request itself, dispatched when the field is
  committed by Enter or by the focus leaving it) and the device facts (device, base frame, virtual). `Joint` states the
  joint that carries the link - its name, its parent link, its type, axis, limits and current value - and then the
  fields that edit it: pose, axis, travel limits and dynamic limits, each committed as `set_joint` when it is finished.
  The joint's kind and the link it hangs from are stated as two DISABLED choices (a combo holding the value among the
  vocabulary it belongs to), because creation fixes both (`add_link`).
  `Visual` and `Collision` are LIVE EDITORS over the row they list: the page states its slot's count, lists the entries
  with the Remove verb, and ends with the fields of the SELECTED entry - a kind, its dimensions or file, and a placement
  - each committed edit rewriting that row (`setVisual` / `setCollision`, or the file-reading command), Add appending the
  default geometry; the Visual page also states which library entry one visual draws with on a pick
  (`assign_visual_material`). A scene instance disables every field and says why once, below the pages, and an empty
  table shows a sentence instead of a blank frame.
- **A name is basic information, and the parent and the kind are fixed**: the name is the `Basic` page's first field
  rather than a strip above the pages, because a strip visible on every page repeats, inside each page, a fact the
  `Basic` page names and leaves the panel with one row no page owns (`G1`, `G3`). A link's parent and the kind of the
  joint that carries it are stated at creation (`add_link`) and the panel never edits them, so the `Joint` page states
  both as disabled choices beside the joint's facts; a parent combo with an Apply button was a capability the product
  does not use, and a refusal that had to put the shown parent back (`C8`, `G4`, `G8`).
- **One widget is shared, and only where the meaning is identical**: `PlacementEdit` (the six X/Y/Z + roll/pitch/yaw
  boxes, millimetres and degrees) states the joint's pose and both geometry placements, so its range, precision,
  suffixes and wheel rule are stated once. Nothing else is shared: the two geometry pages each own their fields in the
  `.ui` file, because a visual and a collision are different subjects - a collision is an approximation with no
  material, a visual draws and carries one - and a form spanning both pages ties two pages to one layout, so either
  change becomes a change to both (`G5`, `G8`).
- **The arrangement is a file, the words are the product's**: every caption is written by the constructor through
  `vn::appfw::translate()`, because `lupdate` extracts a `.ui` literal under the form's own class name and the build
  embeds one context (`robotstudio`), which the translation gate refuses. A `.ui` file also cannot promote a class that
  lives in a namespace (`uic` writes the promoted type unqualified), so each page creates the `PlacementEdit` it needs
  and inserts it into the group whose layout the file describes.
- **Three classes, three subjects**: `LinkInfoJointPage` owns the Joint page - its two disabled choices and its fields -
  and answers what they state (`spec`, `delta`); `LinkInfoGeometryPage` owns ONE geometry page, is instantiated twice
  (Visual and Collision) and answers the same kind of question (`source`, `placement`, `delta`); `LinkInfoPanel` owns
  what the three share - the resolved subject, the read-only facts, the document and the verbs. Both page classes carry
  the panel's name because neither is usable outside it, and the panel binds each to a short local alias so its own code
  reads `page`, not a repeated owner. A page asks and the panel answers, so neither page holds a document and no rule
  below a page is written twice for the two slots (`G1`, `G5`, `G12`).
- **Why**: the panel used to be an identity strip plus a summary plus three pages fed by three plugin-private form
  classes, so the arrangement could not be read - or adjusted - in one place, a name lived outside every page, and the
  two geometry pages were two copies of one form whose fields had to mean two things (`G5`, `G7`). One file with one
  page per subject makes a layout change a layout diff and a behaviour change a behaviour diff (`G11`, `G12`), and it
  closes a `G8` finding: the parent field existed for a re-parent no surface needs, while `set_link_parent` stays the
  kit's and the command's capability.
- **Boundary**: the redesign changes no seam - the same facts (`valueText` / `fieldVisible`), the same verbs, the same
  command paths and the same refresh rule (`2.31`) - and removes three plugin-private widgets (`LinkIdentityForm`,
  `JointEditForm`, `GeometryEditForm`) with the panel's `reparentTo` / `parentChoice` / `parentEditable` seams. The
  pages are the panel's presentation choice, not a framework contract: the dock id and the title stay as they were; the
  pages are `Basic` / `Joint` / `Visual` / `Collision`.

### 2.35 The plugin is six layers, and an implementation lives in a `.cpp` (G5, G10, G11, G12)

- **What**: `plugins/robotstudio/src` is one directory per layer - `documents/` (the document family, its payloads and
  openers), `scene/` (the robotics-to-graphics walk and the one view), `panels/` (the panel base, the shared panel
  vocabulary, the one placement input, the six docks and the link panel's two page classes), `forms/` (the product's
  command input form), `ribbon/`
  (the Edit tab and the Backstage pages), `commands/` (one header/.cpp pair per command and its shared support helpers) - and the plugin's own module stays at
  the root. A header DECLARES: the class, its documentation, its constants and its one-expression accessors; a
  same-named `.cpp` defines everything else. A widget whose arrangement is worth seeing while it is edited also has a
  same-named `.ui` file beside its `.cpp`, which the `.cpp` includes as `ui_<Name>.h` (AUTOUIC generates it; the suite
  that compiles the plugin's sources turns AUTOUIC on for the same reason). Three files stay header-only, each for a
  stated reason: `commands/OpenRobotFile.hpp` (a template recipe over a reader), `panels/PanelIcons.hpp` (six
  resource paths, no behaviour) and `panels/FieldValue.hpp` (the numeric vocabulary the panels share: three
  tolerances, two comparisons and the spelling a table shows, all one-expression functions).
- **Why**: one class per header is what keeps a panel navigable, but a header that ALSO holds the implementation makes
  every consumer compile it, hides the file's real size (a 1380-line header read as "one class" while being a whole
  widget), and keeps the compiler from building it once. The layer directories answer the other half: a flat directory
  of 53 headers said nothing about which file belonged to which subject, and the count grew with every feature (`G5`,
  `G11`, `G12`). The one-expression accessors stay in the class because a caller reads them where it reads the
  contract; a formatter, a walk or a switch moves out because it is behaviour (`G4`, `G7`).
- **Boundary**: nothing crosses a seam differently - same classes, same names, same public members, same translation
  units. Each layer is a private include root of the plugin AND of the GUI suite, so a header keeps its bare name
  (`#include "PanelBase.hpp"`) and no include states a path; the include-hygiene rule reads a bare quoted include as
  the same-directory group, which is exactly what these are. The GUI suite globs the plugin's `src/**/*.cpp` (minus
  the module's own TU, whose plugin metadata must exist once per process), so a new file is compiled by both without a
  second list to edit (`G10`: the omission used to surface as an undefined symbol at link time).

### 2.36 A geometry is a shape and a placement, and one table states the kinds (G1, G9, G12, G14)

- **What**: `GeometrySource` names a row of `kit::geometryTypes()` plus the values that row reads (`size_mm` for a
  primitive, `file` for a mesh); `GeometryPlacement` is the offset/rotation pair; `GeometrySpec` is the two. The table
  is keyed by the MODEL's `vn::Type` descriptor - `Box::desc()`, `Mesh::desc()` - not by a second enumeration, and each
  row carries its stable token, the `kDimension*` bits it reads, the file extensions its picker offers and its factory.
  `buildShape()` resolves the row and delegates; `readShapeFile()` is the one mesh door (`readRigidObject()` calls it
  too); `geometryTypeOfShape()` / `geometrySize()` / `geometryPlacement()` are the read half. BREP and a point cloud are
  model classes the table does not offer yet: their shapes still show their own `ShapeType`, but no row creates one.
- **Why**: a visual and a collision are the same shape and placement in two slots, so one vocabulary states both and the
  form, the commands and the builder read one list (`G1`, `G13`). Keying by the model's descriptor means a kind is named
  once: `vn::Type::obtain()` gives one process-wide descriptor per C++ type even across images, so the kit's table, a
  plugin and a third-party consumer agree (`G9`). The table is a CREATE vocabulary, not a shape taxonomy: a stored mesh,
  BREP or point cloud is shown by its `ShapeType`, and adding a kind is one row plus one factory, not a branch in the
  form or the command (`G9`).
- **Boundary**: a file is a SOURCE, not a shape field: Vine's `Mesh` carries no path, so a stored shape does not
  remember the file it came from; the path lives in the draft and the IO owns it afterwards (`G14`). The table holds no
  translated word (a token is ASCII; the surface owns the words, `2.23`). A typed call cannot select a non-default
  parameter set, so `add_collision` / `add_visual` state ONE set whose `shape` names the row and whose `size` / `input`
  are both optional; the body answers `InvalidArguments` for the field the chosen row needs (`G4`).
- **Rejected**: a second `PrimitiveKind` enumeration (two names for one kind); `std::variant` in the public value (ABI
  layout and access noise); storing the file path on `Visual` / `Collision` (a second truth beside the package's IO,
  `G1`); a mode switch inside one set (a typed call cannot select it). Full argument:
  `../decisions/ADR-2026-12-08-a-geometry-is-a-shape-and-a-placement.md`.

### 2.37 A geometry row is edited where it is listed, and a visual keeps its material (G1, G3, G4, G6, G13)
- **What**: `setCollisionBody()` / `setVisualBody()` (`kit/GeometryEdit.hpp`) write one shape and one placement into the
  entry at an index, keeping the body's list order; the owner wrappers `setLinkCollision()` / `setLinkVisual()` (a device
  DEFINITION) and `setObjectCollision()` / `setObjectVisual()` (a scene WORKCELL) resolve the owner, refuse an index the
  body does not have, and answer `changed == false` when the body already states that geometry.
  `RoboticsDocument::setCollision()` / `setVisual()` are the family's two verbs, and `set_collision` / `set_visual` are
  the two commands declared for both document types - the one edit that reads a file (a mesh) still travels as its
  command, because the read belongs on a worker. The link information panel's two geometry pages are LIVE editors over
  the row they list: selecting a row states it, every committed field rewrites it (`2.34`), Add appends a default
  geometry and Remove drops the row, and there is no Replace button.
- **Why**: a geometry a user got wrong had to be removed and appended again, which moved it to the end of the list and
  renumbered every row after it - the index a surface lists is the row a script addresses, so an edit has to keep it
  (`G1`, `G4`). A second button for "write these fields into the row" was a draft whose only job was to be committed, so
  the fields are the row's editor and each commit is the install (`G3`, `G7`): an inspector that needs a button per
  change makes every edit two gestures and leaves the table stating a value the fields do not. The vocabulary stays the
  create pair's one sentence - a geometry is a shape and a placement (`2.36`) - and the arguments stay one grammar: the
  edit's set is the create's set plus the row, so a caller that can create a geometry can edit one without learning a
  second one (`G6`). A visual's library entry is a different fact with its own edit (`assign_visual_material`) and its
  own usage rule, so rewriting a shape never unbinds a material (`G1`, `G13`).
- **Boundary**: THE GRAMMAR STATES A COMPLETE GEOMETRY; THE SURFACE DECIDES WHAT MOVED. An empty field never means
  "unchanged" - one parameter would mean two things - so the panel compares what it states with the row and keeps the
  row's own shape whenever the source did not move (`C34`). That is what lets a stored mesh's, a BREP's or a point
  cloud's placement be edited without its file (`N17`, `RS19`), and a file is stated only when the source itself changes;
  converting a row whose kind this build cannot create is one explicit pick of a creatable kind, and it is the one edit
  no undo can bring back (`RS3`). A kind change, a dimension change and a placement change are the same apply, so a
  visual keeps its material through all three (`G13`).
- **The no-op rule is one comparison**: `detail::statesSameGeometry()` compares the placement (millimetres and degrees -
  the units a surface carries - within 1e-6) and the shape (the same object, or the same table row with the same
  dimensions). A kind whose dimensions the table does not state is never "provably the same", so stating a mesh always
  installs.

### 2.38 A workcell is assembled from three kinds of object, and a device joins it as an instance (G1, G12, G14)

- **What**: `kit::addDevice(cell, device, parent)` places a device definition read from its package into a workcell,
  through the same `Workcell::addObject()` rule a rigid object uses; `add_device` is the command (`input` = the device
  package, `parent` = the mount object, empty = the world frame), declared for the scene type, `LongRunning` because
  the read is I/O, and installed through `WorkcellDocument::applyStructureEdit()` so the state is re-set on the world
  frame. The Edit tab's `Object` group carries the scene's three creations - `Import device`, `Import rigid object` and
  `Add coordinate` (`2.42`) - and the structure tree's menu gains `Import device…` beside `Import rigid object…`.
- **Why**: a scene could import parts but not the robots it exists to assemble - nothing placed a device definition into
  a workcell, so a cell could only be built by opening a package that already carried one. A device IS a `SceneObject`,
  so the answer is the part imports' own answer (`G1`): read, then install through the one structure edit; the new
  command is the missing half of an existing pair, not a second mechanism.
- **Why the ribbon, and not the Backstage**: importing acts INSIDE the open document, while New and Open decide which
  document exists (`2.32`). The two imports therefore sit in one `Object` group, where the group is the subject the
  scene is about, and each button opens its command's declared form, so no surface carries a field of its own (`C8`).
- **Boundary**: the device keeps the name its package states; a name the cell already uses is refused with a sentence
  naming the device (`G4`). The instance is what the scene edits - rename, mount, remove, and its bodies through the
  family (`2.33`) - while its links and joints belong to its DEFINITION, which is the `device` document's content
  (`N18`).

### 2.39 Two pages, two subjects: the shell RENDERS, the product shows the WINDOW (G1, G12)

- **What**: the shell's `vine.tab.render` page is the RENDER page - `Pipeline` (Forward / Deferred) and `Features` (the
  shading modes, Shadows, Anti-aliasing) - and its title says so (`Render`). The product's panel toggles - one
  checked toggle per product dock, grouped by the subject each panel shows (`2.26`) - live on a page of their own,
  `robotstudio.tab.view`, titled `View` (视图) and placed after the editing tab.
- **Why**: both pages answer "what do I see", at two different levels - rendering decides how the picture is MADE, a dock
  toggle decides what the WINDOW shows beside it. Putting the toggles on the shell's page (the first form of this batch)
  read that page as "the window's arrangement", which it is not: it is the render pipeline and its switches, and a
  product's dock has no place among them (`G1`). Two pages named View left one name meaning two things; one subject per
  page is what lets a reader find "where do I get the teaching panel back" on the page named after the window (`G12`).
- **Boundary**: the render page's ID says what the page IS - `vine.tab.render` - because products anchor to it by id;
  its role stays `RibbonTabRole::View`, the conventional placement category (Home / View / Tools / Plugins / Help),
  which says only where the page sits and which a product's own View page shares. The product's page is a product
  contribution in full: its id, its title, its group id, the toggle labels and the icons.

### 2.40 A command earns a surface entry by its subject, not by existing (G1, G4, G8, G12)

- **What**: a command gets a ribbon entry only when one of two holds - it has NO clickable subject (reload the open
  document, CREATE something that does not exist yet, toggle a panel, switch the render path), or it belongs to the
  document's LIFETIME (new / open / save), which is the Backstage's subject (`2.32`). A verb that names an EXISTING row
  (remove / rename / re-parent / set a value / assign) lives on that row's surfaces, and the palette (`show_commands`)
  lists the whole registered catalogue, so an entry is never the only door.
  Applied to this product's commands: Backstage = `create_device` / `create_scene` / `open_device` / `open_scene` (the
  write half, `save_document` / `save_document_as`, is this product's Save page beside them, `2.32`);
  ribbon = `reload_document` and the three creates of an open document - `add_link`, `add_device`, `add_rigid_object` -
  because there is nothing of theirs to click yet; subject surfaces =
  `remove_link` / `rename_link` / `set_joint` / `set_link_parent` (the link list's menu and the link
  information panel), the four material verbs (the materials list and the Visual page), the six geometry verbs (the
  Collision and Visual pages), `rename_object` / `mount_object` / `remove_object` (the object tree's menu); the product's
  View page = the six panel toggles; the shell's Render page = pipeline and shading (`2.39`).
- **Why**: an entry is a claim - "you can do this, here" - so a second entry for a command whose subject already offers
  it is a second path to one act (`G1`), and a button standing on a page that names no subject is one a reader has to
  guess about (`G12`). The registered command list is the palette's subject, not a checklist a surface must cover
  (`G8`: the question is whether an entry should exist, not whether the command does): this product's editing page holds
  four entries under the rule, not twenty-five. That is also what makes "the page cannot hold them" a non-argument -
  the argument another page was built on, whose tab-per-document-type form `D17` already rejects.
- **Boundary**: the rule is about the ENTRY, never the command: a command exists once, may have zero entries, stays
  registered and palette-reachable, and its availability is still the command's own fact (`document_types`, read by
  the framework); a surface never restates a command's document types (`D17`), it states a refusal policy (`2.41`).
  "Only when" states a
  necessary condition, not an obligation: `add_material`, `add_collision` and `add_visual` have no entry because their
  list surfaces state them in a visible form beside the rows. What a create verb may never do is depend on a menu of the
  thing it must first create - the link chain's only control was a right-click on an existing row, so `add_link` is on
  the ribbon while `remove_link` stays on that row's menu (`T49`).

### 2.41 A group for another document's subject is not shown; everything else keeps its entry greyed (G1, G11, G12)

- **What**: the Edit tab's groups state the refusal policy that matches what they name. `Link` (`add_link`) and
  `Object` (the two imports) are `CommandRefusalPolicy::Hide`: their verbs act on ONE document type, so they stay away
  while the window is empty and while the other type is open - the group's title band leaves with its last hidden
  entry. `Document` (`reload_document`) keeps the default `Disable`: it serves both types, so it is the one entry the
  tab states before a document exists, greyed with its reason.
- **Why**: a greyed entry this window cannot use is the worst of both - it takes the room of a usable entry and suggests
  a condition the user cannot reach. An empty window shows only what survives being empty, and opening a document makes
  the verbs of its type appear, which reads as the ribbon following the choice that was just made. The judgement is
  still the command's declaration, read by the framework (`2.32`, `D17`): the surface states a policy, never a
  document-type table.
- **Boundary**: hiding is for a refusal about WHICH document is open (`NeedsDocument`, `WrongDocumentType`); the busy
  gate, a selection or a missing view keep greying with their reason, because they can come back while the user works
  (`ADR-2026-12-08`). `Remove link` and the link's other verbs are untouched: they stay on the row's menu (`2.40`). A
  user who looks for `add_link` with no device open finds it in `show_commands`, where the refusal is stated - the
  palette is the complete catalogue (`2.32`).

### 2.42 A coordinate is a kind of scene object, not a rigid object with an empty body (G1, G8, G12, G13)

- **What**: `vn::robotics::workcell::Coordinate` derives from `SceneObject` and adds exactly one thing - `kind()`
  answers `SceneObjectKind::Coordinate` (`SceneObjectKind` now names `Device` / `RigidObject` / `Coordinate`). It owns
  no body, no joints and no attributes: its name and its base frame's pose ARE the object, and mounting, renaming,
  removing, the parent/child tree and the workcell's unique-name and cycle rules come from `SceneObject` unchanged.
  `kit::addCoordinate(cell, name, parent)` is the edit (an empty name, a taken name and a foreign mount frame each
  answer a sentence) and `add_coordinate` is the command; the Edit tab's `Object` group and the structure tree's menu
  both offer it.
- **Why a class and not a flag on a rigid object**: a rigid object is an `IRigidBody` whose two geometry lists are the
  point of it, and an empty `visuals()` / `collisions()` is a valid STATE of that class, not a second kind of thing -
  a reader could never tell "a part that has no geometry yet" from "a reference frame", and every surface that lists
  bodies would have to special-case the empty one (`G1`). A coordinate is the one scene object whose subject is the
  frame itself, and `G13` places it on the geometry side of the model, which is where a frame lives.
- **Why it earns its existence**: a cell needs poses that matter - a pedestal, a tool position, a measuring point - and
  without this kind the only way to state one is to attach geometry that does not exist, which then leaks into counts,
  picks and the properties panel (`G8` is about ignoring imagined consumers, not about refusing a fact of the domain).
- **Boundary**: the format writes `<obj type="coordinate">` with the shared `<origin>` and `parent_frame` and no body,
  so a coordinate already in a saved package round-trips (`robotics-io-design.md` 2.2); `WorkcellIO::exportObject()`
  switches on `kind()` and casts per branch, so a fourth kind cannot be written with a third kind's body. The name is
  REQUIRED (a coordinate has no other identity) while the workcell itself accepts an unnamed object - the kit is what
  states that rule, in the same place it states every other scene refusal (`2.19`). Nothing is drawn for a coordinate:
  the scene walk still gives it a node (so the nesting and a future frame gizmo have one place to hang from), its box is
  empty and a pick cannot hit it - that is the honest consequence of a body-less object (`N21`).

### 2.43 A product form is the declaration plus the open document's names (G1, G4, G9, G12)

- **What**: `add_device`, `add_rigid_object`, `add_coordinate` and `add_link` are presented by ONE product form,
  `ProductInputForm`, and that form IS the framework's declaration form (`gui::CommandParameterDialog`) with one
  override. A row exists for every parameter the request names, in declaration order, drawn by what the declaration
  says it is: a `File` is a path field with its picker (the filter is the declared `extensions`), a `String` is a text
  field whose placeholder is the declaration's sentence about an empty value, a `Choice` is a drop-down of the declared
  choices, and a `String` that `names_object` is a drop-down of the OPEN document's own names - the scene's objects, or
  the definition's links in chain order - under the framework's `(Not set)` entry while the parameter is optional.
  `objectNames()` is the only thing the product adds to the framework's form.
- **Why**: the verbs ask the same facts and what differs between them is already DECLARED, so a form that walked the
  declaration itself - its own caption table, its own required check, its own `--name value` spelling, one class per
  verb - was a second grammar beside the one the framework already draws (`G1`, `G9`). What a declaration cannot state
  is the CANDIDATE LIST, because `CommandInfo::parameter_sets` is cached at registration and may not describe an open
  document (`D16`); that fact reaches the form through the dispatch target, which is why these commands register a form
  at all.
- **Boundary**: the form is a PRESENTATION: it reads no package, no mesh and no document content, it creates nothing
  and it dispatches nothing. An empty name and the unset row send NO token, so "empty keeps the package's name",
  "empty asks for the file's stem" and "an empty parent is the world frame" stay the commands' rules; the form's one
  own check is the framework's blank required field (`C38`, `appfw-command-arguments.md` `C16`). A target that is
  neither a scene nor a definition names nothing, and a `names_object` row is then a text field - the console's own
  answer to the same declaration. `add_device` declares an optional `name` because the dialog states the instance's
  identity, and a stated name is written onto the device the read produced before the workcell takes it - the
  uniqueness and mount refusals stay `kit::addDevice`'s (`2.38`).

### 2.44 A scene object's pose is six numbers in a reference frame (G1, G4, G13)

- **What**: `kit::ObjectPose { reference, offset_mm, rotation_deg }` states a scene object's base frame as six numbers in a chosen frame - millimetres and extrinsic-XYZ degrees, the one pose convention `JointSpec` and `GeometryPlacement` already state. `kit::objectPose(object, reference, state)` is the read half (`Frame::frameInFrame(object.baseFrame(), reference, state)` decomposed) and `kit::setObjectPose(cell, object_name, pose, state)` the write: it resolves the object by NAME, refuses a reference frame that is neither the workcell's world frame nor a frame of one of its objects, composes the stated pose through the reference into the object's PARENT frame once (`frameInFrame(reference, parent, state) * poseOf(pose)`), and answers `changed == false` for the pose the object already holds. The frame tree does not change - a placement moves the object's subtree - so a document commits it through `applyContentEdit` as one content change (`2.19`). The six numbers, their composition, their decomposition and their equality rule are the kit's private `PoseConvention.hpp`, the same one a joint edit and a geometry placement read. `SceneObjectPosePanel` (`robotstudio.dock.pose`, title Pose) is the surface: the selected object's name, the scene's reference frames through `ReferenceFramePicker` (`referenceFrames()`: the world frame then every object's base frame - the same list and the same picker the teaching panel's end-effector mode uses), the six `PlacementEdit` fields and Ok / Reset; every finished field calls `RoboticsDocument::setObjectPose()`, which is the scene's verb and the family's default refusal for a device document (`C8`).
- **Why**: a scene could add, rename, mount and remove objects but never state WHERE one sits; the mount names a parent, and nothing else moves the object under it (`G4`). The six numbers need one convention, so the kit composes and decomposes them exactly as a joint's pose and a geometry's placement do (`G6`); the reference frame is part of the value because the same object states different numbers against the world, a table or a device frame (`G4`). Putting the composition in the kit is what lets a future `set_object_pose` command share the panel's write, exactly as `applyJointValues` waits for `set_joint_values` (`RS8`, `2.11`).
- **Boundary**: the panel never writes the workcell: a live field is a document verb (`C8`), and the pose is content because a workcell package writes every object's `<origin>` (`2.7`). Ok and Reset are ONE baseline: selecting an object records its world pose, Ok writes the fields and records the resulting pose as the baseline, Reset writes the baseline back - a scratch gesture, never a second copy of the document. A reference pick restates the numbers and writes nothing. A device document has no scene object, so the panel states that sentence instead of offering fields (`G4`). Multi-selection and a drag gizmo stay `RS2`; a device DEFINITION's link poses are the builder's (`2.18`, `RS1`).

### 2.45 A definition's identity and misc data are content with one page (G1, G4, G12, G14)

- **What**: `kit::setMetadata(device, metadata)` and `kit::setAdditionalParameters(device, parameters)` are the two definition-wide edits: each clones the definition (the `Draft` every edit shares), writes the WHOLE value and answers `changed == false` when every field already states it. `DeviceMetadata` is one value - id, name, description, serial number, manufacturer, model, author, version, the two timestamps, the length unit and the recorded IK solver type - so a page that shows twelve of them writes twelve from the definition's own copy and no field it does not show is lost; `additional_parameters` is the package's free key/value map, refused only for an empty key, because the file writes each entry as `<string name="..."/>`. Both are `DeviceDocument` verbs (`RoboticsDocument::setMetadata` / `setAdditionalParameters`, refused by default for a document that is not a definition), installed through `applyDefinitionEdit` exactly like a link or a body edit (`2.16`). `DeviceInfoPanel` (`robotstudio.dock.info`, title Device Information) is the page, and its name says what it holds - the facts of ONE DEVICE: `Metadata` states the device type, the editable identity/product/version fields, the solver preference a motion device records (a combo over `IKSolverType`) and the joint count and timestamps as facts; `Parameters` is the key/value table with Add and Remove; `Measurement` states the volume a scanner measures through, offered only for a scanner definition (`2.46`). A device document edits; a scene instance shows the same values read-only, like the material library and the link pages.
- **Why**: the reference builder's device information panel is definition content a user repairs without touching geometry, and Vine's model already carries every field (`DeviceMetadata`, `DeviceData::additional_parameters`), plus `DeviceIO` round-trips them - so the missing half was the surface and the two edits, not a model (`G1`). The recorded solver type is a fact of the definition (`DeviceIO` has always applied it after a load), so `MotionDevice::init()` now applies it too: an edit's installed definition answers the solver it records instead of silently resetting a preference the file had. Putting the page's facts nowhere else keeps the read-only properties panel read-only and gives one home per fact (`G12`); the panel's subject - ONE device, a definition or a scene's selected instance - is the same subject the link and material panels read, so no panel invents a second selection rule (`G14`).
- **Boundary**: the page edits CONTENT, so every finished field is one definition install and one content change (`C9`, `C18`); it never re-derives the scene object's display name (`metadata.name` is the definition's own name, not the instance name), never maintains a timestamp or the version (a save-time policy with no consumer today, `RS23`) and states no length-unit choice: `metadata.length_unit` is normalized to millimetres on load and the export unit is an IO option, so an editable field would store a value the writer does not read (`G4`). A scene instance has no definition to install, so its fields are disabled and a finished edit changes nothing (`N24`).

### 2.46 A scanner is a rig whose parts name frames (G1, G4, G12, G13)

- **What**: the scanner is a buildable kind (`deviceKinds()` row `scanner`) whose factory builds a `Scanner` over a `ScannerData` with one base link and no part. What a link of that definition IS, and what it sees with, is `kit/ScannerEdit.hpp`: `LinkRole` (`None` / `Camera` / `Projector`) with `linkRole(device, link_name)` / `setLinkRole()`; `PinholeSpec` (resolution, both clip planes, design intrinsics) with `pinholeSpec()` / `setPinhole()`; `LinkOptics` - the role AND the numbers together - with `linkOptics()`, which is the read the two single-fact functions are projections of; and the measurement volume, read and written as the model's own `Scanner::MeasurementParameters` (`measurementParameters()` / `setMeasurementParameters()`). The model states the role nowhere: a camera or a projector is a part of `ScannerData` that NAMES its frame, and a link's base frame IS the carrier joint's frame, so the role of a link is "the part whose `frame_name` is the joint that carries it". The link information panel's `Optics` page states the role and, when a part exists, its numbers; the device information page states the measurement volume.
- **Why**: the reference builder derives a link's role from its camera/projector lists the same way, and the model was built for it - `OpticalDevice` carries `frame_name`, and the scanner rebinds every part by name when a definition is installed. Adding a `role` field to `Link` would be a second truth beside the part that already names the frame, and the two could disagree the moment one was renamed or a package was edited by hand (`G1`, `G13`). One query answers both facts a surface asks about a link - the part the frame carries and the role that makes the link - so `linkOptics()`, the two single-fact reads projected from it, and `setPinhole()` cannot walk the two part lists differently, and a page that shows both asks once (`G1`, `G10`). One edit family over the same `Draft` also keeps the scanner's parts under the clone-and-install rule the device structure and the material library already follow (`G10`).
- **Boundary**: the base link takes no role, because it hangs on the device's own base frame and no part can name it - the choice is disabled there and the kit refuses it with a sentence, the rule the reference states too (`G4`). A part identifies its frame BY NAME, so a joint with no name is refused rather than stored as a part that will not bind on the next install (`N25`). SWITCHING KINDS KEEPS THE NUMBERS: a camera and a projector are both pinhole parts, so a link that becomes the other kind inherits the resolution, the clip planes and both intrinsic sets the frame already stated - a switch corrects the KIND rather than the lens, and with no undo (`RS1`) a dropped spec would be unrecoverable (`G4`). Clearing has no part to keep them on, so `None` removes the numbers with the part, which is exactly what the file stores. The page states design values only and sets the calibration equal to them: Vine has no calibration editor, and keeping a stale calibration beside a new design would make `effectiveIntrinsics()` answer a field of view nobody typed (`N25`). The volume is the model's own value, not a second spec, so what a page writes is exactly what the file stores (`G1`).

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | One executable and the standard boot | `RobotStudio` builds `AppConfig` from `src/apps/common`, declares splash and `Render`, and calls `runGuiFrontEnd` | landed |
| F2 | `device` document | One `Device` from its `.rsdev` package, its own `State`, change signal and save back to that package | landed |
| F3 | `scene` document | One `Workcell` from its `.rscell` package, its own `State`, change signal and save back to that package | landed |
| F4 | Scene source and the shared view | One `SceneRenderView` registered for both type ids; pose walk, geometry, picking, highlight and framing | landed |
| F5 | Scene object tree panel | A scene's object tree rooted at the world row (a device document states why it has none), device → link/joint expansion, per-object visibility and a selection marker, following the current document | landed |
| F6 | Properties panel | Read-only facts of the selected object (kind, counts, DoF limits) | landed |
| F7 | Teaching panel | One row per DoF of the current scene's motion devices, or six end-effector pose rows per device in a chosen reference frame - each row the subject's caption, its limits and a number in the subject's own unit, a coarse slider and an exact entry - rebuilt when the device set or the mode changes, with the type's editor range for an unbounded joint; an end-effector commit solves IK and applies the nearest solution, `Set as Home` / `Go Home` store and apply the home, a drag poses the picture live and dirties the scene once on release, a refused write is reported and the rows follow the document, and a device document (or a scene with no movable joint) states its own sentence | landed |
| F8 | Commands, ribbon and Backstage | `open_device`, `open_scene`, `reload_document`, the creation verbs `create_device` / `create_scene`, the device edits `add_link` / `rename_link` / `remove_link` / `set_link_parent` / `set_joint`, the material edits `add_material` / `set_material_color` / `remove_material` / `assign_visual_material`, the scene edits `add_device` / `add_rigid_object` / `add_coordinate` / `rename_object` / `mount_object` / `remove_object` / `set_home`, the six geometry verbs `add_collision` / `remove_collision` / `add_visual` / `remove_visual` / `set_collision` / `set_visual`, an Edit tab after `vine.tab.render` with the Document, Link and Object groups, where the Link and Object groups hide with a document-type refusal (2.41), a Backstage New page (one entry per device kind, then the workcell), an Open page and a Save page (`save_document` / `save_document_as`), each entry carrying the product's own icon | landed |
| F9 | Kit | Read/save rules with reasons, scene-edit compositions, summaries and the chain walk (`deviceChain` / `carrierJoint`); headless and published as `RobotStudio` | landed |
| F10 | Test seams | A headless kit suite, the plugin compiled into the GUI suite, and an installed-layout smoke | landed |
| F11 | Conformance and the stated deviation | The template's checklist, minus the second front end, with the reason and the trigger | partial |
| F12 | Link list panel | One device's chain as rows - the base link at the root, each joint as the edge to the link it carries, and the visual/collision counts - plus the chain readout; a row click selects the link; the row's context menu dispatches Add link and Remove link | landed |
| F13 | Link information panel | The selected link's name and device facts, its rigid-body counts and materials, and the parent joint's axis, limits and current value in the joint's own unit, in Basic / Joint / Visual / Collision pages plus an Optics page for a scanner definition (`2.46`), with the Joint page hidden for a link that hangs on no joint; the joint's kind and parent link are stated as disabled choices because creation fixes them, the name field dispatches `rename_link` when it is committed, the Joint page carries the pose / axis / limit fields (`set_joint` on commit), and the Visual and Collision pages are live editors over the row their table selects (`2.37`) | landed |
| F14 | Device definition edit | `kit::deviceKinds()` builds a definition's first shape (one base link, the row's kind); `kit::addLink` + the `add_link` command append a link and its joint; a definition edit always installs one complete new definition | landed |
| F15 | Link-level edit surface | `rename_link`, `remove_link` and `set_joint` edit a complete new definition through the kit's rules; the installed definition carries the surviving joints' pose by name, and the two builder panels state the edit as a command instead of mutating the model | landed |
| F16 | Scene object edit surface | The structure tree's context menu dispatches `add_device` / `add_rigid_object` / `rename_object` / `mount_object` / `remove_object`; the kit's scene compositions answer `EditResult`, a structure edit rebuilds the state and keeps the surviving devices' pose, and a refused or no-op edit changes nothing | landed |
| F17 | Material list panel | The builder device's named materials as rows - name, colour swatch, count of link visuals that use each - plus a form that adds a colour material, recolours the selected one and removes an unused one through the kit's rules; a scene shows the selected device's library read-only | landed |
| F18 | Visual material assignment | The link information panel's Visual tab lists the shown link's visuals and dispatches `assign_visual_material`, which writes the library entry's name and object into one visual through the kit's rules; a scene shows the same table read-only | landed |
| F19 | Link re-parenting | The link information form's parent row lists the device's links and dispatches `set_link_parent`, which re-points the carrying joint under the chosen parent through the kit's base-link and cycle rules; the subtree moves with the joint's placement | landed |
| F20 | Device kinds and creation | `kit::deviceKinds()` is the closed kind table; the `device` type declares `kind` as its creation choice and `create_device` (and the New menu) create one of that kind | landed |
| F21 | New scene | The `scene` type has a create factory (an empty, named workcell) and `create_scene` binds it | landed |
| F22 | Saving a document | Both documents write through one `saveAs()` and state the package as their save format; `save_document` / `save_document_as` are the Backstage's Save page (`2.32`), and the Edit tab's Document group binds `reload_document` | landed |
| F23 | Panels start hidden, with a way back | The eight panels are docked and collapsed at start; the product's View page (`robotstudio.tab.view`) carries one toggle group per panel subject (`Document` / `Device` / `Scene`) that toggles each panel and follows a close by the panel itself (`2.26`, `2.39`) | landed |
| F24 | Collision and visual geometries | A geometry is a shape and a placement: `GeometryTypeInfo` / `GeometrySource` / `GeometrySpec` / `buildShape()` state it against the `IRigidBody` seam, and `addCollisionBody` / `addVisualBody` and their removals append it to one of the body's two lists. `add_collision` / `remove_collision` and `add_visual` / `remove_visual` are each one command pair declared for both document types and editing a link of a device or a rigid object of a scene through the family; the owner is `owner` or the selection. The link information panel's Collision and Visual pages are live editors over the selected row, Add appends the default geometry, and a scene instance's tables and fields are read-only | landed |
| F25 | A geometry kind is one table row | `kit::geometryTypes()` is the create vocabulary, keyed by the model's `vn::Type` descriptor: `box` / `cylinder` / `sphere` / `mesh`, each with its token, dimensions or file filters and factory; `buildShape()` refuses a kind the table does not hold, and the commands' `shape` choice, the form's picker and the size/file rows all read that one list. A stored mesh, BREP or point cloud still shows its own `ShapeType`; a kind is added by one row plus one factory | landed |
| F26 | A geometry row is edited where it is listed | Selecting a row states its kind, dimensions and placement in the page's fields; every commit rewrites that row through `setVisual` / `setCollision` (or the file-reading command), so it keeps its index and its neighbours and a visual keeps its material. An edit that states what the body holds answers `changed == false`; a kind the create table does not hold keeps its placement editable and converts on an explicit pick; a scene instance is read-only | landed |
| F27 | A device joins a scene as an instance | `add_device` reads a device package on a worker and installs it through the structure edit, so the cell owns one more object and the state is re-set on the world frame; a taken name is refused with a sentence naming the device. The Edit tab's `Object` group and the structure tree's menu both offer `Import device` beside `Import rigid object` | landed |
| F28 | A dirty close asks | The product installs the close question: a document the base rule refuses to close silently asks save / discard / cancel in the product's words, and a document with no source saves through a save-as in its own format | landed |
| F29 | A quit asks too | The window's close gate asks in the close's order - work acting on an open document first, then every unsaved document, then work again - so closing the window cannot discard content or steal work a command still uses | landed |
| F30 | A coordinate is a scene object with no body | `Coordinate` derives from `SceneObject` and answers `SceneObjectKind::Coordinate`; `add_coordinate` (name required, parent optional) creates one through `kit::addCoordinate` and the structure edit, the tree lists it with its own kind word, and the properties panel counts it beside the rigid objects (`2.42`) | landed |
| F31 | The product's input form | The commands whose value names an object of the open document are presented by ONE form, which is the framework's declaration form plus that document's names: a file row filtered by the declaration's extensions, a name row whose empty state is the declaration's answer, a choice row, and a parent row listing the open scene's objects or the open definition's links under the framework's unset entry (`2.43`, `F16`, `F27`, `F30`) | landed |
| F32 | A scene object's pose panel | The selected scene object's base frame is stated as six numbers in a chosen reference frame (`2.44`): the kit's `ObjectPose` / `objectPose()` / `setObjectPose()` compose and decompose the one pose convention, `SceneObjectPosePanel` (`robotstudio.dock.pose`) picks the frame through `ReferenceFramePicker` and writes every finished field through `RoboticsDocument::setObjectPose()`, Ok / Reset keep one baseline, and a device document states its own sentence | landed |
| F33 | Device information panel | The open definition's identity/product/version metadata, its recorded IK solver and its misc key/value parameters are edited in place (`2.45`); every finished field installs one complete definition through `setMetadata` / `setAdditionalParameters`, a scene instance is read-only, and `MotionDevice::init()` applies the recorded solver so an installed definition answers what it records | landed |
| F34 | Scanner links and their measurement volume | A `scanner` definition builds from the catalogue; the link information panel's `Optics` page states a link's role (`Link` / `Camera` / `Projector`, derived from the part that names its frame) and its pinhole numbers, and the device information page's `Measurement` page states the origin frame and the three view planes (`2.46`) | landed |

### 3.2 F1 One executable and the standard boot

- **Behaviour**: `gui/main.cpp` declares the display name "Vine Robot Studio", the build's product id, the description, `config.splash.enabled = true` and `config.host.capabilities = HostCapability::Render`, then returns `apps::runGuiFrontEnd(config, argc, argv)`.
- **Constraints**: `C1`, `C2`, `C3`.
- **Requirements**: `R1`.
- **Acceptance**: `T1`.
- **Caveats**: `P1`.

### 3.3 F2 `device` document

- **Behaviour**: the type id is `device`. `open_device` reads the file through `kit::readDeviceFile` (on a worker, with progress) and installs a `DeviceDocument` built from the result; the opener records `DocumentSource{u8"file", path}`. The document exposes `device()`, `state()`, `changed`, `isDirty()`, `save()` and `canClose()`; `reload_document` calls the family's `RoboticsDocument::reload()`, whose device rule re-reads the file through `kit::readDeviceFile`, adopts the content, clears dirty and broadcasts once.
- **Constraints**: `C4`, `C5`, `C9`, `C10`, `C11`.
- **Requirements**: `R2`, `R3`, `R4`, `R11`.
- **Acceptance**: `T2`, `T3`, `T4`.
- **Caveats**: `N2`, `P2`, `P3`.

### 3.4 F3 `scene` document

- **Behaviour**: the type id is `scene`. `open_scene` reads through `kit::readWorkcellFile` and installs a `WorkcellDocument`; the same lifecycle as F2 plus scene edits (`add_rigid_object`, `remove_object`, `rename_object`, `mount_object`, joint state on release), each of which calls one kit composition and announces one change.
- **Constraints**: `C4`, `C5`, `C9`, `C10`, `C11`, `C12`.
- **Requirements**: `R2`, `R3`, `R4`, `R9`, `R11`.
- **Acceptance**: `T2`, `T3`, `T5`, `T6`.
- **Caveats**: `N3`, `P2`, `P4`.

### 3.5 F4 Scene source and the shared view

- **Behaviour**: `SceneRenderView` is a `DocumentView` over a `RenderControl` and its `SceneView`; it builds the scene from the document's `SceneSource` through `sceneFromSource`, keeps the object/leaf tables, installs the pick tool (navigation keeps its unclaimed presses), draws the selected object by swapping its leaves to the view's one highlight material - each leaf gets its OWN material back on deselect - and frames a selection. It declares the recipe's axis-gizmo overlay and its frame-rate readout, so every document's picture carries the bottom-left orientation gizmo and the number, each measured on that area's own frames. It is registered for `device` and `scene`; a build that draws no geometry (a new device's one base link, an empty scene) still shows the document's root frame as a view-owned coordinate-frame marker - decoration rather than content, kept out of the leaf table, so it is not pickable and dirties nothing. Without it an empty document is a blank area that reads as a failed render.
- **Constraints**: `C6`, `C7`, `C13`.
- **Requirements**: `R5`, `R6`, `R7`.
- **Acceptance**: `T7`, `T8`, `T44`, `T45`, `T53`.
- **Caveats**: `N1`, `P5`.

### 3.6 F5 Scene object tree panel

- **Behaviour**: dock id `robotstudio.dock.structure`, titled `Scene Object Tree`, two columns (name, kind). THE TREE IS A SCENE'S: its root row is the workcell's world frame (named by the frame itself, kind `World`), a top-level object hangs under the world row, every other object under the object that owns the frame it is mounted on, and a device row expands to its link/joint chain - the base link first, then each joint and the link it carries - so a joint is shown where it sits between two links. A device document owns no workcell and therefore no object tree: the panel shows the sentence that the tree belongs to a scene instead of listing the definition the link list already shows. Only object rows carry a check box, because visibility is a `SceneObject` decision and neither the world frame nor a link is one; a row click asks the view to select the object the row belongs to (a joint row selects its device, the world row selects nothing). Rows are rebuilt on a content change; a selection change only moves the marker (`C17`).
- **Constraints**: `C8`, `C13`, `C17`.
- **Requirements**: `R7`.
- **Acceptance**: `T9`.
- **Caveats**: `P6`, `P8`.

### 3.7 F6 Properties panel

- **Behaviour**: dock id `robotstudio.dock.properties`, a fixed set of rows whose text changes and whose unsupported rows are hidden. The document block (type, title, objects, devices, rigid objects, frames) is counted from the document's `SceneSource`; the selection block shows name and kind, and - for a device - device kind, model, link/joint/DoF counts, visual/collision counts and joint ranges from `kit::deviceSummary` and the motion device's bounds; for a rigid object - its visual and collision counts. Read-only; a device's identity and product facts are its own page's (`3.34`).
- **Constraints**: `C8`, `C13`, `C17`.
- **Requirements**: `R7`.
- **Acceptance**: `T9`.
- **Caveats**: `N4`.

### 3.8 F7 Teaching panel

- **Behaviour**: dock id `robotstudio.dock.teaching`. The panel's fixed shell is `TeachingPanel.ui` - the mode and reference pickers, the rule that closes them, the sentence and the two home verbs - while the rows are built in code, because a row exists only when a device states a degree of freedom (`2.34`). A scene answers one group per motion device that states a degree of freedom; the rows scroll, because a workcell may hold several devices, and there is no device picker (`D13`). Each group opens with its device's name, and once there is more than one device the name is followed by the rule that separates that group from the next. The mode and reference-frame pickers are a block of their own, closed by a rule above the rows, so they do not read as the first two rows of a device. Every row on screen states its value in ONE column width, the widest value the rows need, because a field sized by its own unit would put a pose group's millimetres beside its degrees at two widths. Two modes share one write: one function states a device's rows and takes the gesture half as its argument. Joint teaching answers one `JointSlider` per degree of freedom, bounded by that joint's own `dofInfos()` (`isBounded()`; an unbounded joint gets the range its type is taught in) and initialised from `device->getQ(state)`; a row is captioned by the degree of freedom's ORDINAL inside its device (`DoF 1`, `DoF 2`, ..., each device starting at one) rather than by its joint's name, states its two limits on a line of their own over the slider's two ends, and states its value in the joint's unit (degrees or millimetres, `2.29`) in a slider whose `−` and `+` steps flank it as
one control, with the exact number field after them. End-effector teaching answers six pose rows per device (X, Y, Z, RX, RY, RZ) in a reference frame the picker names (the world frame first, then every scene object's base frame); a commit turns the rows into the end frame's target pose, asks `SerialKinematics::solveIK` for the reachable configurations, lists them as a block of their own under the pose rows - a caption and its rule over a combo that spans the panel, because six joint values need the width and a caption beside the combo would neither fit them nor line up with the rows above - and applies the one nearest the current state. A device whose chain has no end frame or no usable IK solver states that sentence and disables its rows (`2.31`). The end of a gesture - a release, a finished entry, one button click, one keyboard burst, one pose commit - writes the device's whole `Q` through `RoboticsDocument::applyJointValues` as a `Commit` (`2.30`); a refused write is reported and the rows re-sync. A JOINT ROW FOLLOWS THE HAND: every drag move poses the device through the same call as a `Preview` - the state moves, the view re-poses the nodes it keeps and the document is not written - and the release is that gesture's one `Commit`. A refused preview stays quiet, because the release states the same write. An end-effector row does not preview: a pose is SOLVED, and a solver per mouse move would pick a branch per move. `Set as Home` dispatches `set_home` (a panel never mutates the definition, `C8`), and `Go Home` writes `MotionDevice::homeQ()` through the same pose write; both act on the picture's selected motion device, and a scene with none says why. The sentence that replaces the rows is one function of the subject: a device document states that teaching poses a scene and a device definition stores no joint values, a scene with no motion device says so, and a scene whose devices state only fixed joints says THAT (`2.31`). A refresh that finds the same devices in the same mode re-syncs the rows instead of replacing them - a scene's write is announced as `changed` from inside a row's commit - so a write cannot delete the widget whose signal is still running (`C17`, `P8`).
- **Constraints**: `C8`, `C9`, `C10`, `C13`, `C17`, `C28`, `C29`.
- **Requirements**: `R8`.
- **Acceptance**: `T10`, `T35`, `T36`, `T47`, `T48`, `T49`, `T55`, `T56`, `T59`.
- **Caveats**: `N2`, `N3`, `P8`, `P13`.

### 3.9 F8 Commands, ribbon and Backstage

- **Behaviour**: the commands of 2.12 registered with `VN_DECLARE_COMMAND`; a tab `robotstudio.tab.edit` (title `Edit`, 编辑) placed after `vine.tab.render` with groups `Document` (`reload_document`), `Link` (`add_link`) and `Object` (`add_device`, `add_rigid_object`, `add_coordinate`); a Backstage New page (role `New`, provider `robotstudio`) with one entry per buildable device kind (each binding `create_device` with its kind) and one binding `create_scene`, and a Backstage Open page (role `Open`, provider `robotstudio`) with two entries binding `open_device` and `open_scene`, and a Save page (role `Save`, provider `robotstudio`) with two entries binding the shell's `save_document` and `save_document_as` - the commands are the shell's, the promise that this document can be written is the product's (`2.32`). Creating and opening are pages, not buttons, because they decide which document exists (`2.32`). Every button and entry binds a name, carries no logic, and carries the product's own icon from `/robotstudio/icons` (`C14`). A command refused for a fact the open document can outlive stays on the tab and is disabled, its tooltip carrying the framework's sentence; a refusal the document can never satisfy takes its group off the page (`2.41`, `T40`, `T50`). The `device` type registers a create factory, so the shell's `open_document` builds a new robot from it.
- **Constraints**: `C8`, `C14`.
- **Requirements**: `R9`.
- **Acceptance**: `T11`.
- **Caveats**: `P7`.

### 3.10 F9 Kit

- **Behaviour**: the kit API of 2.6, one header per topic (`Load`, `SceneEdit`, `Summaries`), implementation split per topic. `readDeviceFile` / `readWorkcellFile` dispatch the product packages (`.rsdev` / `.rscell`) and return a reason on failure; `saveDeviceFile` / `saveWorkcellFile` write to the given path; `addRigidObject` reads the mesh through `vn::MeshIO` and builds a `RigidObject`; `mountObject` validates against `Workcell::changeObjectParent`; `applyHome` / `applyQ` write the `State`.
- **Constraints**: `C4`, `C12`, `C15`.
- **Requirements**: `R10`, `R11`.
- **Acceptance**: `T2`, `T5`, `T6`.
- **Caveats**: `N5`, `N6`, `P3`.

### 3.11 F10 Test seams

- **Behaviour**: a new headless suite links `robotstudio::Kit` and no `vn::Appfw` (the link line is the boundary's proof); the GUI suite compiles the plugin's own translation units (its `src/**/*.cpp`, globbed, minus the module's own TU) and includes their headers, so it drives the documents, the scene walk, the view and the panels exactly as `load()` registers them; an installed-layout CTest (`robotstudio_product_layout`) pins the executable name, the plugin under `plugins/vine/robotstudio`, the shared shell root and the product package's `RobotStudioConfig.cmake`. There is no console suite because there is no console front end.
- **Constraints**: `C16`.
- **Requirements**: `R12`.
- **Acceptance**: `T12`.
- **Caveats**: `P1`.

### 3.12 F11 Conformance and the stated deviation

- **Behaviour**: the product is reviewed against the template's checklist; item 2 ("two thin front ends") is deviated from on purpose: one executable, because no consumer needs a second command surface. Every other item keeps its rule and its proof.
- **Constraints**: `C1`–`C16`.
- **Requirements**: `R12`.
- **Acceptance**: `T12`.

### 3.13 F12 Link list panel

- **Behaviour**: dock id `robotstudio.dock.links`, title "Link List". The chain of `builderDevice()` as a tree with ONE ROW PER LINK: the base link at the root and every other link under the link that carries it, each with its kind and its visual and collision counts. The joint is the nesting EDGE and never a row of its own - a joint row would name one link twice (the joint and the link it carries) and turn a two-level list into a three-level walk - and its type, axis, limits and value are the information panel's facts (`3.14`). The kind column states what the LINK is - an ordinary link, a camera or a projector - read through `kit::linkRole()` from the optical part that names the link's frame (`2.46`), so the column and the Optics page use one vocabulary. A readout under the tree states the link / joint / degree-of-freedom counts from `kit::deviceSummary`. A row click selects that link in the view (`View::selectLink`), and a view selection moves the marker without replacing the rows. A row's context menu dispatches `add_link` (through the declared form) and `remove_link` (with the row's link), so the list is the builder surface the reference tool has (`2.18`).
- **Constraints**: `C8`, `C13`, `C17`.
- **Requirements**: `R13`.
- **Acceptance**: `T15`.
- **Caveats**: `P6`.

### 3.14 F13 Link information panel

- **Behaviour**: dock id `robotstudio.dock.link_info`, title "Link Information". One tab widget with four pages
  (`LinkInfoPanel.ui`) and nothing above them. `Basic` states the link's name - committing the field dispatches
  `rename_link` - and the device, base frame and virtual facts. `Joint` states the joint's kind and the link it hangs
  from as two disabled choices, then the parent joint's name, axis, limits and current value from the document's state,
  in the joint's own unit, then the joint's pose, axis, travel and dynamic limits, each committed as `set_joint` when
  the field is finished - the page is hidden for a link that hangs on no joint. `Visual` states the visual count and the
  referenced material names, lists the link's visuals with the library entry each draws with (a pick dispatches
  `assign_visual_material`) and the Remove verb, and holds the fields of the selected visual - every commit rewrites it
  (`2.37`). `Collision` states the collision count and lists the bodies (index, shape, size, offset, rotation) with the
  same Remove verb and the fields of the selected body. Add appends the default geometry in both pages. A refusal shows
  the kit's sentence and puts the fields back to the definition (`2.17`, `2.18`, `2.33`). A refresh caused by a pose or a selection restates the facts only, a content change moves the fields'
  baselines and keeps a field the user changed, and only a different link fills them again (`2.31`, `2.34`). A scene
  instance shows the same pages read-only and says why once, below them.
- **Constraints**: `C8`, `C13`, `C17`, `C28`, `C30`, `C31`, `C32`.
- **Requirements**: `R13`, `R24`, `R25`.
- **Acceptance**: `T15`, `T37`, `T38`, `T42`.
- **Caveats**: `N4`, `P8`, `P14`."

### 3.15 F14 Device definition edit

- **Behaviour**: a definition starts from a catalogue row (`kit::deviceKinds()`, `2.23`): one `MotionDevice` of that kind, metadata `name`, and one base link named `base`; `kit::addLink(device, LinkSpec)` clones the definition, validates the name / parent / joint rules and returns a complete `DefinitionEdit`; the `add_link` command reads `name`, `parent` and `joint` and nothing else - creation states the link's identity and the kind of joint that carries it, while that joint's axis, limits and pose stay `set_joint`'s facts (`3.14`) - installs the definition through `DeviceDocument::installDefinition()` and selects the new link. An empty `parent` names the selected link, else the base link; a definition with no links accepts no parent at all and the new link becomes its base link. A refusal returns the kit's sentence and changes nothing.   `add_link` is presented by the product's one input form (`ProductInputForm`, `2.43`): its `parent` parameter states
   `names_object`, so the row lists the open definition's links in chain order, and the unset row sends no `--parent` so
   the command's own "selected link, else the base" rule runs; the joint choices come from the declaration. The rows
   read Name / Parent / Joint, and the declaration's sentence is the name field's placeholder (`3.32`). The form
   presents only the parameters the request names, so a call that already carries `--name` is asked for the rest alone.
- **Constraints**: `C8`, `C9`, `C18`.
- **Requirements**: `R13`.
- **Acceptance**: `T13`, `T14`, `T15`.
- **Caveats**: `N7`, `N8`.

### 3.16 F15 Link-level edit surface

- **Behaviour**: `kit::renameLink`, `kit::removeLink` and `kit::setJoint` answer a complete `DefinitionEdit`; `kit::jointSpec` reads the joint's editable state (axis, limits, offset, extrinsic-XYZ rotation). The commands `rename_link` / `remove_link` / `set_joint` install the result and announce one change; the link list's context menu dispatches Add link and Remove link, and the link information form states a name and a joint's axis/limits/pose. A refused edit answers the kit's sentence and leaves the definition untouched; an edit stating the current values installs nothing. The install carries the surviving joints' pose by name, clamped to their new limits.
- **Constraints**: `C8`, `C9`, `C18`.
- **Requirements**: `R13`, `R14`.
- **Acceptance**: `T16`, `T17`, `T18`.
- **Caveats**: `N8`, `P9`.

### 3.17 F16 Scene object edit surface

- **Behaviour**: the structure panel's context menu on an object row dispatches `rename_object…`, `mount_object…`, `remove_object`, and `add_rigid_object…` for the document; it also offers `add_device…` for the cell (`2.38`) and `add_coordinate…` for a reference frame (`2.42`), so a device, a part and a coordinate are created from the same place, and all three open the product's create form (`2.43`). Each command names its object by the `object` argument or the picture's selection, and `parent` names the mount target (empty is the world frame). The kit reads a mesh through `readRigidObject` (optionally on a worker), installs it with `addRigidObject`, renames and removes with `Workcell`'s rules, and mounts through `changeObjectParent`'s cycle check; `WorkcellDocument::applyStructureEdit` rebuilds the state and keeps every surviving device's pose by name, committing once.
- **Constraints**: `C8`, `C9`, `C12`, `C19`.
- **Requirements**: `R15`.
- **Acceptance**: `T19`, `T20`, `T21`.
- **Caveats**: `P6`, `P10`.

### 3.18 F17 Material list panel

- **Behaviour**: the panel lists `builderDevice()->materials()` - the device document's own definition, or the picture's selected device in a scene - with each entry's name, a colour swatch and the number of link visuals that reference it (`kit::materialUseCount`). Add dispatches `add_material` with a name and four 0..255 channels; Apply colour dispatches `set_material_color` for the selected entry; Remove dispatches `remove_material`; `Pick colour…` fills the four channels from the system picker (alpha included) and writes nothing itself, so Apply stays the one write. A used entry is refused with the link named, a taken name is refused, and a non-colour material shows no swatch and cannot be recoloured. A device document is editable; a scene instance is read-only.
- **Constraints**: `C8`, `C9`, `C18`, `C20`.
- **Requirements**: `R16`.
- **Acceptance**: `T22`, `T23`.
- **Caveats**: `P11`, `P12`.

### 3.19 F18 Link visual material assignment

- **Behaviour**: the link information panel's Visual tab lists `builderLink()`'s visuals with their index, shape name and the library entry each draws with; the combo offers `builderDevice()->materials()`; Apply material dispatches `assign_visual_material` for the selected row. The kit writes that one visual's name and object from the entry, refuses an unknown link / index / entry and an empty name, and answers a visual that already names and resolves the entry as unchanged. A scene instance shows the same table read-only.
- **Constraints**: `C8`, `C9`, `C18`, `C21`.
- **Requirements**: `R17`.
- **Acceptance**: `T24`, `T25`.
- **Caveats**: `P11`.

### 3.20 F19 Link re-parenting

- **Behaviour**: `set_link_parent` is dispatched by the command, not by a panel: a link's parent is fixed at creation
  (`add_link`), and the link information panel's Joint page reads it as a fact. The kit re-points the carrying joint at
  the new parent, refuses the base link, an unknown name and a cycle, and answers the current parent as unchanged; a
  refusal leaves the definition as it was (`2.22`, `2.34`).
- **Constraints**: `C8`, `C9`, `C22`.
- **Requirements**: `R18`.
- **Acceptance**: `T26`, `T27`.
- **Caveats**: `N11`.

### 3.21 F20 Device kinds and creation

- **Behaviour**: `kit::deviceKinds()` returns one row per buildable kind (id, `DeviceKind`, factory) and `findDeviceKind(id)` looks one up; the `device` type registers those ids as its `kind` creation choice (default `manipulator`) and its factory builds the row's definition, titled `Untitled manipulator` / `Untitled external axis` / `Untitled positioner`. `create_device` declares the same choice and creates + selects the document; the Backstage New page binds one entry per row with its kind fixed (`2.32`).
- **Constraints**: `C9`, `C15`, `C23`.
- **Requirements**: `R19`.
- **Acceptance**: `T28`.
- **Caveats**: `N12`.

### 3.22 F21 New scene

- **Behaviour**: the `scene` type registers a create factory that builds a `Workcell` named `Untitled scene` and a `WorkcellDocument` with no source; `create_scene` creates + selects it, and the Backstage New page offers it after the device kinds (`2.32`).
- **Constraints**: `C15`, `C24`.
- **Requirements**: `R20`.
- **Acceptance**: `T29`.
- **Caveats**: `N13`.

### 3.23 F22 Saving a document

- **Behaviour**: `DeviceDocument::saveAs()` writes with `kit::saveDeviceFile` and `WorkcellDocument::saveAs()` with
  `kit::saveWorkcellFile`; each records the source only when the kit accepted the write, and each `save()` is
  `saveAs(source())`, so there is one write path per document. `saveExtensions()` answers the package form the kit's
  two save lists name. The Edit tab's Document group binds `reload_document`, gated by the command policy;
  `save_document` and `save_document_as` have no RIBBON button, because a write is a file decision
  and the Backstage's Save page states it (`2.32`, `F8`).
- **Constraints**: `C25`.
- **Requirements**: `R21`.
- **Acceptance**: `T30`, `T31`.
- **Caveats**: `N14`.

### 3.24 F23 Panels start hidden, with a way back

- **Behaviour**: `installPanels()` docks the eight panels - the object tree and the link list on the left, every fact or
edit surface on the right - and then collapses them all, so the window opens with
the picture alone; `installRobotStudioRibbon()` gives the toggles a page of their own - `robotstudio.tab.view`, titled
`View`, placed after the editing tab (`2.39`) - and builds one toggle group per panel subject (`Document` / `Device` /
`Scene`, `2.26`) with `appfw::gui::DockPanelToggles`: one large checkable button per panel, labelled with the panel's
title and carrying the panel's own icon (`PanelIcons.hpp`, `DockPanel::setIcon()`), checked while the panel is on
screen. A subject with no panel gets no group. A click hides an on-screen panel, restores a hidden one into the right
side's tab group, and unpins an auto-hidden one; a panel closed with its own X unchecks its toggle.
- **Constraints**: `C26`.
- **Requirements**: `R22`.
- **Acceptance**: `T33`.
- **Caveats**: `N15`.

### 3.25 F24 Collision and visual geometries

- **Behaviour**: the link information panel's Collision page lists `builderLink()`'s collision bodies with their index,
  shape, size, offset and rotation; the Visual page lists its visuals with the kind each shape states and the library
  entry each draws with. Each page carries its own fields: `Kind` names a row of `kit::geometryTypes()`; a primitive row
  enables only the dimensions it reads, a mesh row shows the file field, and the placement is stated by the page's
  `PlacementEdit` in the link's base frame. Add dispatches `add_collision` / `add_visual` and, on success, the appended
  row is selected; Remove dispatches the matching remove command for the selected row. A mesh read runs on a worker
  (`LongRunning`), a primitive completes without suspension. The kit refuses an unknown link, a kind the table does not
  hold, a missing or non-positive dimension and an index outside the list; a scene instance shows the tables and
  fields read-only.
- **Constraints**: `C8`, `C9`, `C18`, `C32`.
- **Requirements**: `R25`.
- **Acceptance**: `T41`, `T42`.
- **Caveats**: `P15`.

### 3.26 F25 One table states the geometry kinds

- **Behaviour**: `kit::geometryTypes()` returns the rows in surface order: `box`, `cylinder`, `sphere`, `cone`, `ellipsoid` (each with the
  `kDimension*` bits it reads) and `mesh` (with the loader's extensions). `geometryTypeOf()` / `geometryTypeFromToken()`
  / `geometryTypeOfShape()` answer the row for a model descriptor, a token and a stored shape;
  `geometrySize()` / `geometryPlacement()` are the read half a table shows; `buildShape()` resolves the row and calls
  its factory, and a File row reads through `readShapeFile()` (the same mesh door `readRigidObject()` uses).
- **Constraints**: `C33`.
- **Requirements**: `R26`.
- **Acceptance**: `T43`.
- **Caveats**: `P16`.

### 3.27 F26 A geometry row is edited where it is listed

- **Behaviour**: selecting a row of the Collision or Visual table states that geometry in the page's fields - its kind,
  the dimensions the kind reads or the file a new mesh needs, and the offset/rotation in the link's base frame - and
  EVERY COMMIT rewrites that row through `RoboticsDocument::setCollision()` / `setVisual()`: a finished dimension, a
  finished placement, a picked kind. The row keeps its index and its neighbours, a visual keeps the library entry it
  draws with, and the table follows each install. An edit that states what the body already holds answers
  `changed == false`, so the document is not dirtied. A row whose kind the create table does not hold states its family
  word, keeps its placement editable, and converts when the user picks a creatable kind. A mesh source - the one edit
  that reads a file - dispatches `set_collision` / `set_visual`, which reads it on a worker. A scene instance's tables
  and fields stay read-only. Add appends the table's first kind at 100 mm and selects it; Remove drops the selected row.
- **Constraints**: `C34`.
- **Requirements**: `R27`.
- **Acceptance**: `T46`.
- **Caveats**: `N17`.

### 3.28 F27 A device joins a scene as an instance

- **Behaviour**: `add_device` takes the device package (`input`), the instance's name (`name`, empty = the package's
  own) and the object to mount on (`parent`, empty = the world frame); the read runs on a worker with the command's
  progress, and the install is one structure edit, so the workcell owns the device, its link and joint frames join the
  state, and every surviving device keeps its pose. The added device is selected; a name the cell already uses, a
  parent that is not this workcell's frame and a path the device door refuses each answer their sentence. The Edit
  tab's `Object` group offers `Import device` and `Import rigid object`, and the structure tree's menu offers
  `Import device…` beside `Import rigid object…`; all three create entries open the product's dialog (`3.32`).
- **Constraints**: `C35`.
- **Requirements**: `R28`.
- **Acceptance**: `T47`.
- **Caveats**: `N18`.

### 3.29 F28 A dirty close asks

- **Behaviour**: `RobotStudioPlugin::load()` installs `robotstudio::askToKeepChanges` on the document manager
  (`CloseQuestion.hpp`) in every host with `Widgets`. The framework asks it only when a document's own `canClose()`
  refused - which, since the family overrides no close rule, is every dirty document - and after its busy gate. The
  question shows `Save` / `Discard` / `Cancel` in the product's words: Save writes back through `save()` when the
  document has a source, and through a `QFileDialog` + `saveAs()` when it has none (the type's `saveExtensions()` and
  `suggestedFileName()` build the picker); Discard allows the close; Cancel leaves the document open and dirty. A
  failed write keeps it open and says so, and a host nobody can answer answers Cancel.
- **Constraints**: `C36`.
- **Requirements**: `R29`.
- **Acceptance**: `T51`.
- **Caveats**: `N19`.

### 3.30 F29 A quit asks too

- **Behaviour**: `RobotStudioPlugin::installQuitQuestion()` installs the window's close gate (`Window::setCloseGate`) in
  every host with `Widgets`; `askToQuit()` answers in the close's order: work still acting on an open document first (a
  refusal naming the command, before any question is asked), then the same `CloseQuestion` once per document that
  cannot close silently, then the work again once a question ran. A cancelled question leaves the application open and
  presents nothing. The open set is read by id for every question, because a dialog runs an event loop; a document that
  closes meanwhile is skipped. The gate is removed in `unload()` together with the document question.
- **Constraints**: `C37`.
- **Requirements**: `R30`.
- **Acceptance**: `T52`.
- **Caveats**: `N20`.

### 3.31 F30 A coordinate is a scene object with no body

- **Behaviour**: `vn::robotics::workcell::Coordinate` derives from `SceneObject`, and its `kind()` is the whole of it - `SceneObjectKind::Coordinate`, a third value beside `Device` and `RigidObject` (`2.42`). `add_coordinate` declares `name` (required, the object's identity) and `parent` (optional, empty = the world frame), calls `kit::addCoordinate` through the document's structure edit, commits one change and selects the new object; its dialog is the scene creates' shared one (`3.32`). The structure tree lists it with the kind word `Coordinate`, and the properties panel counts it in its own `Coordinates` row and names its kind when it is selected, with no Visuals or Collisions row invented for it.
- **Constraints**: `C8`, `C9`, `C12`, `C19`.
- **Requirements**: `R31`.
- **Acceptance**: `T54`.
- **Caveats**: `N21`.

### 3.32 F31 The product's input form

- **Behaviour**: `add_device`, `add_rigid_object`, `add_coordinate` and `add_link` are presented by one product form, `ProductInputForm`, registered for those four names in the host's input-form table when a window exists. The rows ARE the request's declaration (`2.43`): a file row (its field plus the picker, filtered by the declaration's extensions), a name row whose placeholder is the declaration's sentence about an empty value, a choice row, and a parent row that lists the open document's own names under the framework's `(Not set)` entry. The captions are the declaration's short labels (File / Name / Parent / Joint) and the descriptions become the fields' placeholders or the drop-downs' tooltips. OK answers `--input`, `--name` and `--parent` in declaration order, omitting a blank optional value and the unset row; a required field left blank keeps the form open with the framework's sentence, and closing or Cancel is the cancellation the collector reads as "nothing was asked". A request that names nothing answers the empty call without a window, and a command with no registered form keeps the generated dialog.
- **Constraints**: `C8`, `C38`.
- **Requirements**: `R32`.
- **Acceptance**: `T57`, `T58`.
- **Caveats**: `N22`.

### 3.33 F32 A scene object's pose panel

- **Behaviour**: `SceneObjectPosePanel` is the scene's mover. It shows the selected object's name, a reference-frame picker filled by `referenceFrames(sceneSource())` - the world frame, then every object's base frame - and the six `PlacementEdit` fields; a finished field states its pose in the chosen frame and calls `RoboticsDocument::setObjectPose(owner, pose)`, the scene overriding the family's refusal. Ok records the current pose as the Reset baseline, Reset writes it back, and a reference pick only restates the numbers. A device document (no scene object) and no selection state their own sentences with the fields disabled.
- **Constraints**: `C8`, `C9`, `C17`, `C39`.
- **Requirements**: `R33`.
- **Acceptance**: `T60`.
- **Caveats**: `N23`, `P16`.

### 3.34 F33 Device information panel

- **Behaviour**: dock id `robotstudio.dock.info`, title Device Information, three pages (`Metadata`, `Parameters` and the scanner-only `Measurement`). `Metadata` states the device type (a fact), eight editable fields (`ID`, `Name`, `Description`, `Serial number`, `Manufacturer`, `Author`, `Model`, `Version`), the IK solver combo (a motion device only, the entries being `IKSolverType` values), and the joint count and the two timestamps as facts. `Parameters` lists `additionalParameters()` as key/value rows with Add and Remove; a row whose key is still empty states no parameter. Every finished field and every changed cell composes the WHOLE value from the definition's own copy and calls `RoboticsDocument::setMetadata()` / `setAdditionalParameters()`; the install announces one content change, so the page re-reads and a refused edit reports the kit's sentence and keeps the definition's values. A scene instance shows the same values read-only (fields, table and buttons disabled) because a workcell object has no definition to install. Two rows stating one key are refused and the table is restated. The `Measurement` page - a scanner definition only, because no other kind stores a volume - states the origin frame (`None` or one of the device's named frames) and the near / best / far planes as width x height at a distance; every finished field writes the whole volume through `RoboticsDocument::setMeasurementParameters()`, and a device that is not a scanner does not offer the page (`2.46`).
- **Constraints**: `C8`, `C9`, `C17`, `C18`, `C40`.
- **Requirements**: `R34`.
- **Acceptance**: `T61`, `T62`.
- **Caveats**: `N24`, `P18`.

### 3.35 F34 Scanner links and their measurement volume

- **Behaviour**: a `scanner` definition starts from the catalogue as one base link with no camera, projector or volume. The link information panel gains an `Optics` page, offered only for a scanner definition: a `Role` choice (`Link` / `Camera` / `Projector`, disabled for the base link and for a scene instance) and, when the link carries a part, its pinhole numbers (width, height, focal X/Y, center X/Y, near and far plane). Picking a role installs the part on the link's carrier joint and clears whatever role the link had - a switch to the other kind keeps the numbers the frame already stated, and clearing drops them with the part; a finished number writes the whole pinhole spec through `RoboticsDocument::setPinhole()`, and the link list's `Kind` cell states the same role word. The device information page's `Measurement` page (`F33`) states the origin frame and the three view planes.
- **Constraints**: `C8`, `C9`, `C17`, `C41`.
- **Requirements**: `R35`.
- **Acceptance**: `T63`.
- **Caveats**: `N25`, `P19`.

## 4. Public Interface

### 4.1 The existing surface the product builds on

| Interface | Contract | Notes |
|---|---|---|
| `Workcell` | owns every scene object; `addObject` / `removeObject` / `changeObjectParent` / `changeObjectName` derive the tree from frames | `src/robotics/core/sdk/vine/robotics/workcell/Workcell.hpp` |
| `Device` | one definition plus scene identity; `init(DeviceData)`, `links()`, `joints()`, `getQ(state)` / `setQ(q, state)` | same directory |
| `MotionDevice` | home, joint bounds and limits; `kinematics()` -> `SerialKinematics` | same directory |
| `IRigidBody` | the body seam: `visuals()` / `setVisuals()` and `collisions()` / `setCollisions()`, implemented by `Link` and `RigidObject` | same directory |
| `RigidObject` | an `IRigidBody` (visuals + collisions), no joints | same directory |
| `Coordinate` | a scene object that is only its name and its pose: no body, no joints; `kind()` is `SceneObjectKind::Coordinate` | same directory |
| `Frame` | the pose carrier; `frameInWorld(frame, state)` is the only world-pose query | `kinematics/Frame.hpp` |
| `State` | one `QState` per frame tree, keyed by the tree root | `kinematics/State.hpp` |
| `SerialKinematics` | `solveIK(pose, guess)` and the `setIKSolverType` choice | `kinematics/SerialKinematics.hpp` |
| `DeviceIO` | `.rsdev` package load and save over a path or a `Vfs` | `robotics-io-design.md` 3.1.1 |
| `WorkcellIO` | `.rscell` package load and save over a path or a `Vfs` | `robotics-io-design.md` 3.1.2 |
| `Document` | `typeId` / `title` / `isDirty` / `canClose` / `source` / `save` | `appfw-document-model.md` |
| `DocumentManager` | `registerType`, `registerOpener`, `open`, `create`, `currentChanged` | same page |
| `Scene` | the graphics scene the view fills | `graphics-scene.md` |
| `geometryFromShape` | one `models::Shape` -> one `graphics::Geometry` | `src/viz/graphics/sdk/vine/graphics/Geometry.hpp` |
| `sceneFromModel` | the model-to-scene walk whose leaf table is the shape SceneBuild copies for workcells | `src/viz/graphics/sdk/vine/graphics/SceneBuild.hpp` |
| `DocumentViewRegistry` | one view factory per document type id | `appfw-render-view.md` |
| `DockPanelManager` | the panel registry: `createPanel` with a product-prefixed id | `appfw-app-hosts.md` |

### 4.2 The product's own surface (planned)

| Interface | Contract | Notes |
|---|---|---|
| `robotstudio::Kit` | the product library: read/save, definition edits, scene edits, summaries | `kit/sdk/robotstudio/kit/`, package `RobotStudio` |
| `readDeviceFile` / `readWorkcellFile` | path + `ProgressRange` -> owning read result with a reason | `robotstudio/kit/Load.hpp` |
| `EditResult` | `ok`, `changed`, `reason` for one kit composition | `robotstudio/kit/SceneEdit.hpp` |
| `readRigidObject` / `RigidObjectRead` | a mesh file -> one `RigidObject` with exactly one visual, named by the argument or the file's stem, owned by nobody until `addRigidObject` installs it | `robotstudio/kit/SceneEdit.hpp` |
| `addRigidObject` / `removeObject` / `renameObject` / `mountObject` | the scene compositions over `Workcell`; each answers `EditResult`, a null mount frame is the world, and a no-op answers `changed == false` | `robotstudio/kit/SceneEdit.hpp` |
| `applyContentEdit` / `applyStructureEdit` | a scene edit's two document entries: commit one change, or rebuild the state on the world frame and restore the surviving devices' q by name before committing | plugin-private (`WorkcellDocument.hpp`) |
| `applyDefinitionEdit` | a device definition edit's document entry: the kit call runs against the definition the document owns; a refusal answers the kit's sentence, a no-op installs nothing, a change installs one complete definition | plugin-private (`DeviceDocument.hpp`) |
| `EditSupport` | the command layer's two shared answers: the one `kit::EditResult` -> command result mapping every edit command shares (a refusal is `Failed` with the kit's sentence, a no-op is `Success` with it, a change is `Success`), and `sceneViewOf()` - the one cast of a dispatch's `DocumentView` to the product's picture, null when it carries none | plugin-private (`commands/EditSupport.hpp`) |
| `SceneEditSupport` | the scene commands' shared resolutions: which object an argument names, which frame `parent` names, and `selectCreatedObject()` - the picture selects the object a scene edit just created | plugin-private (`commands/SceneEditSupport.hpp`) |
| `DeviceEditSupport` | the definition commands' shared resolutions: the device document, the selected link (validated against the definition), the carrier joint, the link an optional argument names; and the two selections an edit leaves - `selectLink()` for a created link, `selectDevice()` for a removed one | plugin-private (`commands/DeviceEditSupport.hpp`) |
| `GeometryTypeInfo` / `geometryTypes` / `geometryTypeOf` / `geometryTypeOfShape` / `geometryTypeFromToken` / `GeometrySource` / `GeometrySpec` / `ShapeBuild` / `buildShape` / `readShapeFile` / `addCollisionBody` / `addVisualBody` / `removeCollisionBody` / `removeVisualBody` / `geometrySize` / `geometryPlacement` | the geometry vocabulary: the create table keyed by the model descriptor with its token, dimensions, file filters and factory; the source/spec a call states; the one builder and the one mesh reader; the append/remove pair over an `IRigidBody` for each slot; and the read half a surface shows | `robotstudio/kit/GeometryEdit.hpp` |
| `setCollisionBody` / `setVisualBody` | the in-place replacement: one shape and one placement written into the entry at an index, the body's order kept, a visual's material binding untouched | `robotstudio/kit/GeometryEdit.hpp` |
| `setLinkCollision` / `setLinkVisual` / `setObjectCollision` / `setObjectVisual` | the owner halves of a replacement: resolve a link of a definition or a `RigidObject` of a scene, refuse an index the body lacks, and answer `changed == false` for a geometry the body already states | `robotstudio/kit/DeviceEdit.hpp`, `robotstudio/kit/SceneEdit.hpp` |
| `addDevice` | places a device definition into a workcell at a mount frame, through the same `addObject()` rule a rigid object uses | `robotstudio/kit/SceneEdit.hpp` |
| `addCoordinate` | creates a coordinate (a reference frame with no body) at a mount frame; an empty or taken name and a foreign frame are refused | `robotstudio/kit/SceneEdit.hpp` |
| `add_device` | the command: the device package, the instance's name (empty = the package's) and the mount object, read on a worker and installed through the structure edit | commands (`commands/AddDeviceCommand.hpp`) |
| `add_coordinate` | the command: a required name and an optional parent, installed through the structure edit and selected | commands (`commands/AddCoordinateCommand.hpp`) |
| `set_collision` / `set_visual` | the two edit commands: the create pair's grammar plus the row, declared for both document types | commands (`commands/SetCollisionCommand.hpp`, ...) |
| `RoboticsDocument::workcell` | the workcell a document's content IS (null for a device definition); the scene counterpart of `definitionDevice()` | plugin-private (`RoboticsDocument.hpp`) |
| `MaterialSpec` / `addMaterial` / `removeMaterial` / `setMaterialColor` | the material library's edits: a named colour entry, a removal refused while a visual uses it, and a recolour that replaces the shared object and rebinds its visuals | `robotstudio/kit/DeviceEdit.hpp` |
| `materialUseCount` | how many link visuals reference a library entry (by pointer or by name) - the one usage predicate the removal rule and the panel share | `robotstudio/kit/DeviceEdit.hpp` |
| `assignVisualMaterial` | binds one visual of one link to a library entry, writing the name a package round-trips and the object a draw uses; refuses an unknown link / index / entry and answers unchanged only when both halves already name it | `robotstudio/kit/DeviceEdit.hpp` |
| `setLinkParent` | re-points the joint that carries a link at another parent link, keeping the joint object and its placement; refuses the base link, an unknown name and a cycle, and answers the current parent as unchanged | `robotstudio/kit/DeviceEdit.hpp` |
| `setMetadata` / `setAdditionalParameters` | the two definition-wide edits: one `DeviceMetadata` value and one key/value map, each replacing the stored one as a whole and answering `changed == false` when every field already states it; an empty parameter key is refused | `robotstudio/kit/DeviceEdit.hpp` |
| `MaterialListPanel` | the library list with its add / recolour / remove form and usage counts; read-only for a scene instance | plugin-private (`MaterialListPanel.hpp`) |
| `DeviceInfoPanel` | `robotstudio.dock.info`: the definition's metadata fields, its recorded IK solver, its misc key/value table and - for a scanner - the measurement volume; every finished edit writes the document verb, read-only for a scene instance | plugin-private (`DeviceInfoPanel.hpp`) |
| `LinkRole` / `PinholeSpec` / `LinkOptics` / `isScanner` / `linkRole` / `linkOptics` / `setLinkRole` / `pinholeSpec` / `setPinhole` / `measurementParameters` / `setMeasurementParameters` | the scanner's definition edits: what a link is optically (derived from the part that names its frame, read as one `LinkOptics` value), the pinhole numbers of that part, and the measurement volume as the model's own value | `robotstudio/kit/ScannerEdit.hpp` |
| `LinkInfoOpticsPage` | the link information panel's Optics page: the role choice and the eight pinhole numbers of a scanner link; the panel dispatches `setLinkRole` / `setPinhole` | plugin-private (`LinkInfoOpticsPage.hpp`) |
| `DeviceDocument` | type `device`; one `Device` + `State` + `changed` + `save` | plugin-private (`DeviceDocument.hpp`) |
| `WorkcellDocument` | type `scene`; one `Workcell` + `State` + `changed` + `save` | plugin-private (`WorkcellDocument.hpp`) |
| `SceneSource` | root frame + borrowed objects + `State`, what the view reads | plugin-private (`SceneSource.hpp`) |
| `RoboticsDocument` | the family both types derive: identity, type id, `State`, the one `save`/`saveAs`/`saveExtensions`/`reload` contract, the `sceneSource()` both answer, the one pose write with its `JointWrite` flavour (`Preview` poses the state, `Commit` is the gesture's end) and its `poseChanged`, and the one scene-object placement (`setObjectPose()`, refused by default for a device definition) | plugin-private (`RoboticsDocument.hpp`) |
| `SceneBuild` | `SceneSource` -> node tree + object/leaf address tables + the posed nodes (`sceneFromSource`) | plugin-private (`SceneBuild.hpp`) |
| `reposeScene` | re-applies the recorded poses from one state: the whole cost of a joint change | plugin-private (`SceneBuild.hpp`) |
| `SceneRenderView` | the one view, registered for both type ids; `objectBounds` answers the box it would frame | plugin-private (`SceneRenderView.hpp`) |
| `PanelBase` | follow the current document and its view; `rebuild()` vs `onViewStateChanged()` | plugin-private (`PanelBase.hpp`) |
| `SceneObjectTreePanel` / `SceneObjectInfoPanel` / `SceneObjectPosePanel` / `TeachingPanel` / `LinkListPanel` / `LinkInfoPanel` / `MaterialListPanel` / `DeviceInfoPanel` | the eight docks (`robotstudio.dock.structure` / `.properties` / `.pose` / `.teaching` / `.links` / `.link_info` / `.materials` / `.info`); the class names the facts it shows, the dock keeps the user-visible word | plugin-private (`SceneObjectTreePanel.hpp`, ...) |
| `LinkInfoPanel`'s Visual tab | the shown link's visuals (index, shape, material) and the combo that assigns one library entry; read-only for a scene instance | plugin-private (`LinkInfoPanel.hpp`) |
| `addLink` / `renameLink` / `removeLink` / `setLinkParent` / `setJoint` / `DefinitionEdit` | the definition edits: an appended link, a rename, a removal with its base/child rules, a re-parent and a joint's axis, travel and dynamic limits and pose; each answer is a complete definition plus `changed` or the sentence that refused it, and the live definition is untouched | `robotstudio/kit/DeviceEdit.hpp` |
| `DeviceKindInfo` / `deviceKinds()` / `findDeviceKind()` / `kBaseLinkName` | the closed table of buildable device kinds: each row states the id a surface spells, the `DeviceKind` the definition stores and the factory that builds one base link; a kind the product cannot build is absent | `robotstudio/kit/DeviceKinds.hpp` |
| `installRobotStudioDocumentTypes` / `installRobotStudioOpeners` | the product's document surface, installed by `load()` and by the suites alike: the two type registrations with their creation declarations and the four openers | plugin-private (`RoboticsDocumentTypes.hpp`, `DocumentOpeners.hpp`) |
| `create_device` / `create_scene` | the creation verbs: a device of one catalogue kind, and an empty scene; both create through `DocumentManager::create(DocumentCreation)` and select the document | commands (`commands/CreateDeviceCommand.hpp`, ...) |
| `JointSpec` / `jointSpec` | one joint's editable state (axis, travel limits, velocity/acceleration limits, offset, extrinsic-XYZ rotation) and its read side | `robotstudio/kit/DeviceEdit.hpp` |
| `PanelBase::runEdit` | a builder panel's one commit path: dispatch a named edit command with the values its fields state; the panel never mutates a definition | plugin-private (`PanelBase.hpp`) |
| `PlacementEdit` | the six X/Y/Z + roll/pitch/yaw boxes a joint pose and both geometry placements state: millimetres and degrees, one range, one precision, one wheel rule; it owns no model and dispatches nothing | plugin-private (`PlacementEdit.hpp`) |
| `FactRow` | one read-only caption/value row: create it, show it with a fact (or hide it when the fact is empty), find it by its English caption | plugin-private (`FactRow.hpp`) |
| `productText` / `commandText` / `jointKindText` / `deviceKindText` / `ikSolverText` | the product's two Qt/`vn::String` spellings and its three label switches - the joint-kind label, the device-kind word the New page and the properties panel share, and the solver word the device information page lists | plugin-private (`ProductText.hpp`) |
| `CloseQuestion` / `closeQuestion()` / `askToQuit` | the product's answer to a close refusal, and the quit's use of the same question: Save / Discard / Cancel in the product's words, Save writing through `save()` or a save-as; `resolve()` answers the framework's `CloseAnswer` (a failed write states its sentence), and the answer's MEANING is separated from the dialog, so a suite drives every answer without a modal | plugin-private (`CloseQuestion.hpp`) |
| `ProductInputForm` | the product's input form: the framework's declaration-driven dialog plus the open document's names for a `names_object` row (a scene's objects, a definition's links in chain order), registered for the commands whose values name one of them; it copies the request's sets and reads the names while the constructor builds the rows | plugin-private (`ProductInputForm.hpp`) |
| `ObjectPose` / `objectPose` / `setObjectPose` | a scene object's base frame as six numbers in a reference frame (millimetres, extrinsic-XYZ degrees); the read composes through the state, the write resolves the object by name, refuses a foreign reference and a mount-less object, composes the pose into the object's parent frame and answers `changed == false` for the pose it already holds | `robotstudio/kit/SceneEdit.hpp` |
| `RoboticsDocument::setObjectPose` | the scene's one pose verb: the family's default refuses (a device definition holds no scene object), and `WorkcellDocument` commits the kit's answer through `applyContentEdit` | plugin-private (`RoboticsDocument.hpp`, `WorkcellDocument.hpp`) |
| `RoboticsDocument::setMetadata` / `setAdditionalParameters` | the definition's two whole-value verbs: the family's default refuses (a document that is not a definition), and `DeviceDocument` installs the kit's answer through `applyDefinitionEdit` | plugin-private (`RoboticsDocument.hpp`, `DeviceDocument.hpp`) |
| `SceneObjectPosePanel` | `robotstudio.dock.pose`: the selected object's pose in a picked reference frame, the six fields and Ok / Reset; write-through the document verb, with read-only sentences for a device document or no selection | plugin-private (`SceneObjectPosePanel.hpp`) |
| `ReferenceFrame` / `referenceFrames` / `ReferenceFramePicker` | the frames a pose may be stated in - the world frame then every object's base frame, with the label a picker shows - and the one combo that offers them, refilling without announcing and keeping the frame it showed while the scene still offers it; the one list and the one picker the teaching and pose panels share | plugin-private (`ReferenceFrames.hpp`) |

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
| C7 | A scene node is built only by `SceneBuild`; no other unit maps a robotics type to a graphics type. |
| C8 | A panel, ribbon button or Backstage item binds a command name or calls a kit summary. A builder panel never mutates a definition itself: a discrete verb dispatches its edit command (`PanelBase::runEdit`), a live field writes the document verb that command calls (`RoboticsDocument::setVisual` / `setCollision` / ...), and a field that must read a file dispatches the command (2.17, 2.37). |
| C9 | One in-place edit announces one content change; a command or a panel never calls `commitChange()` twice for one act. |
| C10 | The document family overrides no close rule: a dirty document is refused by `Document::canClose()` (the base rule), and the product's close question (`F28`) turns that refusal into save / discard / cancel. A robot document can always be written - the source it came from, or a save-as in the format its type states - so no dirty state is trapped in an unclosable document; undo is absent and is stated as absent. |
| C11 | `save()` writes only through the source the opener recorded and the format that source names; a failed save keeps the document dirty. |
| C12 | Scene edits are kit compositions over `Workcell`; a command or panel never re-implements a name check, a cycle check or a mount rule. |
| C13 | Selection is view state (an object pointer plus an optional link/visual pair); it is never stored on a document, never saved and never dirties. |
| C14 | Every product-owned contribution id carries `robotstudio` (`robotstudio.tab.*`, `robotstudio.dock.*`, Backstage provider `robotstudio`, icon prefix `/robotstudio/icons`); a command name stays unprefixed. |
| C15 | The view and the builder own no document and no robotics object; every pointer they keep is borrowed for as long as the current document lives, and a rebuild drops all of them. |
| C16 | A test links `robotstudio::Kit` or compiles the plugin sources; it never re-implements a kit rule and never asserts a copy of a build constant. |
| C17 | A panel refreshes from the document and the view and keeps no snapshot; a refresh caused by a view-state signal (`selectionChanged`, `poseChanged`) updates text and markers only and never replaces its own widgets. |
| C18 | A definition edit produces a complete new `DeviceData` through the kit and installs it through `DeviceDocument::installDefinition()`; no panel and no command mutates the live definition (2.16). |
| C19 | A scene structure edit rebuilds the document's state on the world frame and restores every surviving device's q by name before its one `commitChange()`; a scene edit that changes no frame tree (a rename) commits without rebuilding (2.19). |
| C20 | A material edit replaces the library's material object and rebinds every visual that referenced it; no edit mutates a material object the live definition shares (2.20). |
| C21 | A visual material assignment writes both `Visual::materialName()` and `Visual::material()` from the library entry and answers unchanged only when both already name it; it never edits the library and never changes another visual (2.21). |
| C22 | A re-parented link keeps its carrier joint: the edit re-points that joint's parent and does not recompose its placement, so the subtree moves with the numbers read in the new parent's frame (2.22). |
| C23 | A device kind is a creation-time fact: it is chosen from `kit::deviceKinds()` and never edited afterwards; a kind the catalogue does not carry is not offered and not accepted (2.23). |
| C24 | A new scene is an empty, named workcell with no source; creating it asks for nothing, because a scene grows through its own edits (2.24). |
| C25 | A document has ONE write path: `save()` is `saveAs(source())`, a save-as records the new source only when the kit wrote the package, and the stated save format is the product package the kit's save list names (2.7). |
| C26 | Every product panel is docked and then collapsed at start, and the product's View page carries one toggle per panel built by `DockPanelToggles`, grouped by the subject each panel shows (2.26); a panel is hidden by its close button, never destroyed (2.26, `appfw-dock-panels.md` 2.3). |
| C27 | A robotics document owns its format rules: the identity, the `State`, `writeSource()`, `saveFormat()` and `reload()` are stated once in `RoboticsDocument` or in the one type that owns the format; a command, panel or script never branches on a document type. `kRoboticsDocumentTypeIds` is the one type list the all-types surfaces read (2.27). |
| C28 | A joint value is converted and formatted by `JointUnits.hpp` only: a revolute degree of freedom is stated in degrees, a prismatic one in millimetres, and no surface scales or suffixes a number itself (2.29). |
| C29 | A numeric control edits only on a gesture aimed at it: a wheel over a slider, or over a spin box that does not hold the focus, never changes it, and a gesture makes ONE content write - a drag poses live and writes on release, an entry when its field is finished, one keyboard burst (2.30). |
| C30 | A refresh caused by a view-state signal rewrites facts only. Only a content change moves a field's baseline (keeping a field the user changed) and only a different subject fills it again (2.31). |
| C31 | A stated joint limit pair is stored ordered, because `lower >= upper` is the model's unbounded sentinel: `(0, 0)` is the only spelling of an unbounded joint, so an inverted pair can never silently become "unbounded" (2.18). |
| C32 | A geometry is created from a built shape and a placement in the owner's base frame; the edit never copies or edits a visual's shape or material, refuses a missing or non-positive dimension the chosen row reads and a file row with no file, and removes a geometry only by the index the panel lists (2.33, 2.36). |
| C33 | `kit::geometryTypes()` is the only create vocabulary: every row is keyed by a model `vn::Type` descriptor, carries one stable token and one factory, and is the list the commands' `shape` choice and the form's picker read; `buildShape()` refuses a type the table does not hold (2.36). |
| C34 | An existing geometry is rewritten at the row a surface lists: the shape and the placement are written into that entry, the body's order and its neighbours are unchanged, a visual keeps its material binding, and a kind this build cannot create has no token - its placement stays editable through the stored shape, and only an explicit pick of a creatable kind converts it (2.36, 2.37). |
| C35 | A device joins a workcell through `Workcell::addObject()` like any other scene object and its frames join the state - so a document installs it through the structure edit, never a content edit; its name is the one the command states, else the one the package states (2.19, 2.38, 2.43). |
| C36 | The close question is the application's: the product states its words, its buttons and what Save does, while whether a close is safe at all stays the document family's base rule (`C10`). The question never closes the document itself. |
| C37 | The window's close gate asks in the close's order: work acting on an open document first (with the command named), then every document that cannot close silently, then the work again once a question ran. A cancel leaves the application open and presents nothing. |
| C38 | Every command whose value names an object of the open document is presented by ONE form (`ProductInputForm`), which is the request's declaration plus that document's names: a row exists only for a parameter the request names, a blank optional value and the unset row send no token - so the commands' own "empty means" rules stay the only ones - and the form's only own refusal is the framework's blank required field (2.43, `appfw-command-arguments.md` C16). |
| C39 | A scene object is placed through `kit::setObjectPose()`: the pose is stated in a reference frame of the SAME workcell (the world frame or a frame of one of its objects), composed into the object's parent frame in one call, and a pose the object already holds answers `changed == false`; a placement never changes the frame tree, so the object keeps its parent (`2.44`). |
| C40 | A definition-wide edit states the WHOLE value: the device information page composes the metadata from the definition's own copy (so a field it does not show survives) and the parameter map from its rows, and `kit::setMetadata()` / `kit::setAdditionalParameters()` compare every field before answering `changed` - no edit composes a value from empty fields (`2.45`). A page does not add a rule the file format does not have: the ID is a free string, the version a free string, and the length unit is not editable because the model normalizes it (`G4`). |
| C41 | A scanner link's optical role is DERIVED from the part that names its frame - the carrier joint's name - and never stored on the link: clearing a role removes the part, switching it replaces it while KEEPING the resolution, clip planes and intrinsics the frame already stated (a camera and a projector are both pinhole parts, and there is no undo to restore them), the base link takes none, and a joint with no name is refused, so a definition's cameras and projectors are the one truth about which link is a camera (`2.46`). |
### 5.2 Requirements

| # | Requirement |
|---|---|
| R1 | `RobotStudio` boots with the splash, reports `Widgets` and `Render`, and logs under the product id. |
| R2 | Both type ids are registered and listed with a display name; the `device` type declares its `kind` creation choice and a create factory, the `scene` type declares a create factory of its own and is also opened from a payload (`2.23`, `2.24`). |
| R3 | Opening a package, editing it and saving it produces a file that loads back to the same object names, frame poses and joint values. |
| R4 | `reload_document` reads the recorded source, replaces the content in the same document, clears dirty and broadcasts once; a failed read leaves the document untouched. |
| R5 | The view draws both documents and shows a device's links posed by the current joint state. |
| R6 | A pick selects the object whose visual was hit and no overlay steals the hit; `frame_selection` frames it. |
| R7 | The scene object tree and properties panels follow `currentChanged` and the document's `changed`, and show the selected row; the tree roots a scene at its world row (a device document states that it has no object tree). |
| R8 | The teaching panel writes a scene's state; each row states the joint's own range in the product's unit, an entry reaches a value the slider's step cannot, a drag poses the picture live and one gesture is one content change, a refused write is reported and the rows follow the document, and a device document - or a scene with no movable joint - shows its own sentence (2.29, 2.30, 2.31). |
| R9 | Every command is reachable from its declared surface, and each command that needs a document or a view answers `NotApplicable` without one; a refusal the MOMENT can remove is stated where the entry is (disabled, sentence in the tooltip), a refusal about WHICH document is open may leave the surface under the `Hide` policy (2.41), and the palette always lists the command with its refusal. |
| R10 | The headless suite exercises the kit with no `vn::Appfw` on its link line. |
| R11 | A failed read or save reaches the command's message with the kit's reason. |
| R12 | The installed layout matches the build contract of 4.3, and the GUI suite drives both documents. |
| R13 | A new device definition starts as one base link; `add_link` states a name, a parent link and a joint kind and appends exactly one link, a refused edit answers its reason and changes nothing, the list shows one row per link with the carrier joint as the nesting edge, and the builder panels name the new link (2.17, 3.13, 3.15). |
| R14 | `rename_link`, `remove_link` and `set_joint` answer the kit's sentence and change nothing when refused; an applied edit dirties the document once, the surviving joints keep their pose, and the two builder surfaces show the result (2.18). |
| R15 | `add_rigid_object`, `rename_object`, `mount_object` and `remove_object` change a scene through the kit, commit once when they change it, refuse a taken name / a cyclic mount / an unreadable mesh with the kit's reason, and leave the surviving devices posed (2.19, `F16`). |
| R16 | `add_material`, `set_material_color` and `remove_material` change a device's library through the kit, commit once when they change it, refuse a taken name / a used entry / a non-colour material, and a recolour reaches every visual that referenced the entry (2.20, `F17`). |
| R17 | `assign_visual_material` binds one visual of one link to a library entry through the kit, commits once when it changes the definition, refuses an unknown link / index / entry and an empty name, and leaves the library and every other visual as they were (2.21, `F18`). |
| R18 | `set_link_parent` re-parents a link through the kit, commits once when it changes the definition, refuses the base link, an unknown link / parent and a cycle, and leaves the carrying joint, the link's geometry and its children as they were (2.22, `F19`). |
| R19 | `create_device` states one kind the catalogue carries, creates that definition through the `device` type's creation declaration, selects the document, and answers the refusal sentence for a kind the catalogue does not carry (2.23, `F20`). |
| R20 | `create_scene` creates an empty scene through the `scene` type's factory and selects it (2.24, `F21`). |
| R21 | Both documents answer `saveExtensions()` with the kit's package list, write through `saveAs()` in one call to the kit, keep the source and dirty flag on a refused write, the Document group binds `reload_document` under the command policy, and the write itself is the Backstage's Save page (`2.32`, `F22`). |
| R22 | The View page's panel groups name every docked panel with its title, in one group per panel subject, its checkbox answers `isOnScreen()`, and a click hides, restores or unpins that panel - including a panel the user closed with its own X (2.26, `F23`). |
| R23 | Opening and reloading are type-free at the command layer: `open_device` and `open_scene` share one read/install recipe and keep only their words and their payload construction, and `reload_document` adopts a device's or a workcell's source through `RoboticsDocument::reload()` and answers `NotApplicable` when there is no source or the target is not a robotics document (2.27). |
| R24 | The link information panel states one joint in one unit in its facts and its form, keeps a draft across a content change, writes back only what the user changed, and offers no Joint page for a link that hangs on no joint (2.29, 2.31). |
| R25 | `add_collision` / `remove_collision` and `add_visual` / `remove_visual` declare both document types and change a rigid body through the document family: a device installs a new definition for a link, a scene commits one content change for a `RigidObject`; an unknown owner / a kind the table does not hold / a missing size or file / an out-of-range index is refused with a sentence, a device name in a scene is refused, and a scene instance's forms change nothing (2.33, `F24`). |
| R26 | The two add commands declare one parameter set (`shape` + optional `size` / `input` + placement + owner); a mesh source is read on a worker and the shape reaches the document already built; the form, the commands and the builder all read `geometryTypes()` (2.36, `F25`). |
| R27 | `set_collision` / `set_visual` declare both document types and state the create pair's parameters plus the row; the panel's fields rewrite the row they state as each is committed (through `setVisual` / `setCollision`), a file source travels as the command, and an edit that states what the body holds answers `changed == false` (2.37, `F26`). |
| R28 | `add_device` is declared for the scene type, reads the package on a worker, resolves `parent` before the read, installs through the structure edit and selects the added device; a taken name, a foreign mount frame and an unreadable package each answer their sentence (2.38, `F27`). |
| R29 | A dirty document is never discarded silently and never left unclosable: its close asks, offering a save (a save-as when it has no source), a discard and a cancel, and an unattended host refuses rather than discards (`F28`, `appfw-close-and-quit.md` `F8`, `2.12`). |
| R30 | Closing the window asks the same question for every unsaved document and refuses while a command still acts on one, so neither a quit nor a save can discard or misdescribe work in progress (`F29`, `appfw-close-and-quit.md` `2.15`). |
| R31 | `add_coordinate` creates one coordinate in the open scene through `kit::addCoordinate` and the structure edit, selects it and dirties the document once; an empty name, a name the scene uses and a foreign mount frame are each refused with a sentence and change nothing, and the tree and properties panel state the object as its own kind (`2.42`, `F30`). |
| R32 | The product's input form presents the request's rows in declaration order: a file row filtered by the declaration's extensions, a name row whose empty state is the declaration's sentence, and a parent drop-down listing the open document's own names under the framework's `(Not set)` entry; a blank optional value and the unset row send no token, and a blank required field keeps the form open (`2.43`, `F31`). |
| R33 | The Pose panel states the selected scene object's base frame in the picked reference frame, writes each finished field as one content change through `RoboticsDocument::setObjectPose()`, restates without writing when the reference changes, returns to the recorded baseline with Reset and records a new one with Ok, and states a sentence with disabled fields for a device document or no selection (`2.44`, `F32`). |
| R34 | The device information page states the open definition's metadata, its recorded solver and its misc parameters; a finished field or a changed cell installs one definition through the document verb and dirties the document once, an edit stating the current value changes nothing, an untouched field survives the edit, a duplicate parameter key is refused and the table restated, and a scene instance's fields, table and buttons change nothing (`2.45`, `F33`). |
| R35 | A `scanner` definition starts as one base link; a link takes the `Camera` or `Projector` role (or loses it) through the Optics page and the link list states it; a switch to the other kind keeps the part's numbers and clearing drops them with the part; a finished pinhole field writes the resolution, both clip planes and the design intrinsics with the calibration following them; the Measurement page writes one origin frame and three view planes; every refused edit reports the kit's sentence and changes nothing, and a definition that is not a scanner offers neither page (`2.46`, `F34`). |

### 5.3 Invariants

| # | Invariant |
|---|---|
| N1 | A scene node or geometry leaf never outlives the document it was built from; a content change drops the whole build. |
| N2 | A device document's joint pose is view state and is never written by `save()`; no product surface poses one, because the teaching panel is a scene surface (3.8). |
| N3 | A scene document's joint values, home and object tree are document content and are written by `save()`. |
| N4 | The robotics module owns object identity and geometry; the document owns containers and the `State`; the view owns nothing but its own scene and selection. |
| N5 | `Workcell` is the only owner of scene objects; no document, panel or view holds a second owning pointer. |
| N6 | A `State` is keyed by the frame tree it was set up on; a document uses its own state for every pose query and never mixes two trees. |
| N7 | The kit answers values and reasons; it never throws for a user-caused failure and never logs in place of answering. |
| N8 | Installing a definition re-poses the document's state at the base frame; a joint that still exists (matched by NAME) keeps its value, clamped to its new limits, and a joint the edit added starts at zero (2.16). |
| N9 | A scene's `State` is built on the document's world frame and keys only joint frames the workcell currently owns; a structure edit rebuilds it before the change is announced (2.19). |
| N10 | A material object in a library is shared by every visual that references it; an edit replaces the object instead of mutating it, and the installed definition is the only one that names the replacement (2.20). |
| N11 | A joint's fixed transform is expressed in its parent link's base frame; re-parenting does not restate it, so the same numbers describe a different world pose after the move (2.22). |
| N12 | The kit carries no UI text: a catalogue row's id is resolved to a title by the surface's switch, and `EveryDeviceKindHasAWordAndOnlyBuildableKindsAreOffered` fails when a row has none (2.23). |
| N13 | A new document has no source: saving it must choose one, so `Save` in its close question is a save-as in the type's own format, and cancelling that picker keeps the document open (2.24, `C10`, `F28`). |
| N14 | `save_document_as` asks through the command layer's `UserIO` read, not a declared parameter, because the filter and the suggested name are per document type; a host that cannot ask answers `Cancelled` and writes nothing (`appfw-document-model.md` `N10`, `RS8`). |
| N15 | A hidden panel still follows the document: every panel subscribes in `follow()` at install time, so opening one shows the current document and no re-subscription happens on restore (2.26). |
| N16 | A row's exact entry is the value a write sends: `JointSlider::value()` is the model's number whether it came from a slider position or from a field, so a typed 123.456 mm reaches the document as 123.456 and no field is quantized by the slider's step (2.29). |
| N17 | A stored mesh does not remember the file it came from (2.36), so the panel's file field is empty when a mesh row is selected and a NEW mesh always states its file; the row's placement is edited without it, through the stored shape (2.37). Keeping the path with the row (so a reload could re-read it) is `RS20`'s trigger. |
| N18 | A device in a scene is an INSTANCE: the scene edits rename it, mount it, remove it and edit its bodies through the family (2.33), while its links, joints and materials are its DEFINITION's, which is the `device` document's content - a scene's own surfaces never edit them (2.38). |
| N19 | The close question runs inside the synchronous close, so its file picker is the product's own modal `QFileDialog` and not the framework's asynchronous `UserIO::getFileAsync` read (which the shell's save-as command keeps using); a host that cannot ask (`isInteractive()` false) answers Cancel, so content is never discarded on the user's behalf (2.9). |
| N20 | The quit question covers documents, not work that named none: `isTargetBusy()` is a per-document fact, so a command with no document does not refuse a quit - the teardown drains its chain (`appfw-close-and-quit.md` `N9`). |
| N21 | A coordinate draws nothing: the scene walk gives it a node (so the nesting and a later frame gizmo have one place to hang from), its box is empty and a pick cannot hit it - a body-less object is selectable from the tree, not from the picture (`2.42`). |
| N22 | A form COPIES what it keeps and reads the rest while the request is alive: the request borrows its declaration AND its target, so the driver copies `sets` in its constructor and reads the open document's names there - a form that kept the span, or asked the document later, would name state the read no longer owns (`2.43`, `appfw-command-arguments.md` C18). |
| N23 | A placement is stated in a frame but stored in another: the object's fixed transform is written in its PARENT frame, so the numbers a surface shows change with the chosen reference while the document changes only when the object actually moves (`2.44`). |
| N24 | The device information page shows the DEFINITION's own values, not the scene object's: `metadata.name` is the device's own name, while the instance name a workcell assigns may differ (a mounted package keeps its own). A scene instance states the same metadata read-only, because a workcell object has no definition to install (`2.45`). |
| N25 | A scanner part identifies its frame by NAME: the definition stores `frame_name`, and `Scanner::init()` rebinds `frame` from it, so the pages refuse a joint that has no name instead of storing a part that cannot bind. The pages state DESIGN intrinsics and set the calibration equal to them: a package written by a tool that keeps a separate calibration loses that difference when this editor writes the part (`2.46`). |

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

- **How it fails**: the object tree panel builds rows once, the document changes through a command, and the panel keeps showing a removed object; clicking it selects an object that no longer exists.
- **How to detect it**: remove an object and look at the panel; the row survives, or a selection names a dead pointer.
- **How to prevent it**: rebuild from the document on every `currentChanged` and `changed`, and clear a selection whose object is gone (`C13`).

### 6.7 P7 A surface that binds the wrong command name

- **How to fail**: a ribbon button or Backstage entry spells a command name that was never registered, so it is permanently disabled or silently does nothing.
- **How to detect it**: the ribbon/Backstage policy test lists the resolved items; a name with no registered command is visible there.
- **How to prevent it**: bind names from the same constants the registration uses, and keep the surface test that asserts the exact item set (MeshStudio's ribbon policy test is the shape).

### 6.8 P8 A panel that rebuilds from inside a slider's signal

- **How it fails**: the teaching panel commits on `sliderReleased`; a scene's write announces `changed`; a panel that replaced its slider rows in the `changed` handler would delete the widget whose handler is still running - Qt aborts, or the gesture corrupts the next event.
- **How to detect it**: drag a scene joint and release; a crash inside `QSlider`, or rows that vanish mid-gesture, is this trap. A debug build shows the rows being deleted while the release handler is on the stack.
- **How to prevent it**: the panel tells "the same devices, new values" (re-sync the slider positions) from "a different device set" (rebuild the rows), and `onViewStateChanged()` never touches the widget set (`C17`). The same rule is why the properties panel only ever changes label text. The "same devices" test compares the device objects: a scene's edits replace neither them nor their joints (`2.19`), so their identity is the whole answer.

### 6.9 P9 A joint with more than one degree of freedom

- **How it fails**: `LinkSpec` appends joints with one degree of freedom, but a loaded definition may carry a joint with several (a planar joint). The link information form would have to state several axes and limit pairs; one `JointSpec` cannot, and applying it would rewrite every degree of freedom the same way.
- **How to detect it**: the form's axis/limit/pose fields stay disabled for such a joint, and `set_joint` answers the kit's "more than one degree of freedom" sentence.
- **How to prevent it**: keep the joint read-only in the form and extend `JointSpec` (a list of per-degree-of-freedom entries) only when a consumer needs to edit such a joint (`RS1`).

### 6.10 P10 A state keyed by a joint frame that no longer exists

- **How it fails**: the scene state maps every joint frame to its offset in the flat `Q`. Removing a device frees its frames but not their keys, so a later object whose joint lands at a reused address reads the removed joint's offset - a wrong `q`, or an index out of range on `setQ`.
- **How to detect it**: pose a robot, remove it, add another and pose it; the second robot's first move jumps. A debug build shows `QState::jointCount()` above the live joint count.
- **How to prevent it**: every structure edit goes through `WorkcellDocument::applyStructureEdit`, which sets the state up again on the world frame after the workcell accepted the edit and restores the surviving devices' q by name (`N9`).

### 6.11 P11 A material mutated through the clone's shared object

- **How it fails**: `DeviceData::clone()` copies the material `intrusive_ptr`, so the draft and the live definition point at ONE `ColorMaterial`. Writing the new colour into that object changes the device the user is looking at, with no `commitChange()` and no dirty flag; a refused edit leaves the colour changed anyway, and the old and new definitions alias one value.
- **How to detect it**: recolour a material and check `isDirty()`; if the document stays clean while the picture changes, the shared object was mutated. Comparing the live device's material colour before and after the edit shows the same leak.
- **How to prevent it**: `kit::setMaterialColor` copies the material into a new object, replaces the library entry and rebinds every visual that referenced the old one (`N10`, 2.20). The draft never mutates a `Material` it did not create.

### 6.12 P12 A material one RGBA field cannot state

- **How it fails**: the material form's four channels recolour a `ColorMaterial`, but a definition may carry a Phong or PBR material. Applying the fields to it would silently discard its diffuse/specular or metallic/roughness surface, and the package would round-trip a different material than the file stated.
- **How to detect it**: a non-colour entry shows no swatch, Apply is disabled for its row, and `set_material_color` answers the kit's "not a colour material" sentence.
- **How to prevent it**: `kit::setMaterialColor` refuses every type but `ColorMaterial`, and the panel disables the verb for such a row instead of guessing a mapping (`G4`).

### 6.13 P13 A dock whose scroll edits a value

- **How it fails**: the pointer sits over a teaching row or a limit field while the user scrolls the dock; Qt's own handler applies the wheel to the widget under the pointer, so the scroll poses the robot (and commits, because a scene's q is content) or changes a limit a later Apply writes - an edit nobody asked for.
- **How to detect it**: scroll a dock with the pointer over a slider; the number moves and the document turns dirty with no click.
- **How to prevent it**: `WheelGuard` is installed on every numeric control of a panel: a slider never takes the wheel, and a spin box keeps it only while it holds the focus (`2.30`, `C29`).

### 6.14 P14 A refresh that throws away a draft

- **How it fails**: the user types a link name or a joint pose, and a signal that has nothing to do with the form - another panel's commit, a pose change, a selection moving elsewhere and back - reseeds the fields, so the typed text disappears with no message.
- **How to detect it**: type a name, trigger an Apply in the material panel or pose the device from a script, and watch the name field.
- **How to prevent it**: `LinkInfoPanel::refresh()` states its reason: a view-state refresh rewrites facts only, a content change rebases the baseline and keeps a changed field, and only a different subject fills the form (`2.31`, `C30`).

### 6.15 P15 A collision body mistaken for a visual

- **How it fails**: a body created by sharing a visual's shape would be saved as renderable geometry, or a collision row edited through the Visual page would change what is drawn; the two would then disagree with what a save writes and what a collision check reads.
- **How to detect it**: a created body and a visual share one `Shape` object, or a collision edit changes the Visual page's shape text.
- **How to prevent it**: `appendDefaultGeometry()` builds a NEW shape from the page's spec and never shares `Visual::shape()` (`2.33`, `C32`); a row that already exists is rewritten through `setCollisionBody()` / `setVisualBody()`, which write only the slot the index names, so a collision edit cannot reach a visual and a visual keeps its material (`2.37`, `G13`).

### 6.16 P16 A pose baseline captured on every refresh

- **How it fails**: the pose panel records Reset's baseline; a refresh caused by the object's own write (or another edit) passes through `rebuild()` and `show()`, and a baseline captured there would be the pose the field JUST wrote - so Reset becomes a no-op, and the selection-time pose is gone.
- **How to detect it**: move the object with a field, then press Reset; the object stays where it is.
- **How to prevent it**: the baseline is captured only when the SUBJECT changes (the selected object pointer) or Ok is pressed, never on a content refresh (`2.44`, `C30`).

### 6.17 P17 A pose baseline recorded against a replaced workcell

- **How it fails**: the baseline names the workcell's world frame; a reload replaces the workcell (and its frames), so a Reset against the recorded frame would write into a tree the object is no longer in - or dereference a stale object.
- **How to detect it**: reload a scene with an object selected and press Reset; a reload clears the view's selection, so the panel must be disabled, not writing.
- **How to prevent it**: the panel reads the selection from the view (`2.9`) and captures the baseline with the object identity; the view's rebuild runs before the panels' content handler and clears a selection whose object disappeared, so a reload leaves no subject and the next selection re-captures the frame (`C15`, `2.44`).

### 6.18 P18 A parameter table rebuilt from inside its own cell signal

- **How it fails**: a cell edit writes the document, the install announces `changed`, and the panel's rebuild clears the table - from inside the `itemChanged` signal the cell is still using. Qt iterates the items as it emits, so the clear can crash or leave the editor pointing at a destroyed item.
- **How to detect it**: edit a parameter cell of a loaded definition; the table disappears or the process dies in the debugger's `QTreeWidget` frames.
- **How to prevent it**: the cell commit is deferred out of the signal (`QTimer::singleShot(0, ...)`), and the panel's own seams commit synchronously only when no signal is running (`3.34`); the metadata fields need no deferral because a rebuild rewrites the same widgets' text (`C17`).

### 6.19 P19 A role written as a field the model does not have

- **How it fails**: a builder that stores a link's camera/projector role on the link (a member `LinkRole role`) and also keeps the part it creates produces two answers to one question. A package read from a file carries only the parts, so the link field starts empty while the camera exists; a rename or a hand edit then makes the two disagree, and a surface states a role the definition does not hold.
- **How to detect it**: load a scanner package and read a link's role; a field that disagrees with the Optics page (or with the picture) is the second copy. A definition whose parts were removed by hand surfaces the same way.
- **How to prevent it**: ask `kit::linkRole(device, link)`, which derives the role from the part naming the carrier joint's frame, and write through `setLinkRole()` - the part IS the role (`2.46`, `G1`, `G13`).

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
| D10 | A units picker per panel, as the reference tool has (degrees / radians, millimetres / metres) | No consumer has asked for one; a product default (degrees, millimetres) stated once in `jointUnits()` removes the two-unit defect, and a picker becomes a change to that one function when it is asked for (`G8`) | backlog `RS14` |
| D11 | Refusing a limit pair stated backwards instead of ordering it | `[10, -10]` is the same interval read backwards; a refusal costs a round trip and would put a second "what is a valid interval" rule beside the model's sentinel (`G1`, `G4`) | `2.18`, `C31` |
| D12 | Writing CONTENT on every slider tick, as the reference tool does | A scene's q is content (2.7), so a tick would be a save-worthy edit and a whole scene rebuild per pixel; the adopted answer is the preview arm - every move poses the state, the release writes once (`2.30`, `C29`) | `2.30`, `C29` |
| D13 | A device picker instead of showing every motion device | Teaching several devices side by side is the product's rule, and the rows now scroll; a picker hides what the user is not looking at (`G8`) | backlog `RS15` |
| D14 | A joint row between two links in the link list (the shape the list had) | A joint row names one link twice - the joint and the link it carries - and turns a two-level chain into a three-level walk; the joint IS the edge between two links, and its type, axis, limits and value belong to the information panel (`G1`, `G12`) | `3.13` |
| D15 | Asking the joint's axis and offset in the create form | Creation would state a placement before the link exists, and `set_joint` already states both facts with the rest of the joint (`3.14`), so the form would be a second answer to where a joint sits - the defect `2.29` removed from the panels (`G1`, `G8`) | `3.15` |
| D16 | New, Save and Save as ribbon buttons (the shape this product shipped) | A creation or write button beside the edits mixes the document's lifetime with its content: a click no longer says whether it acts on the open document or replaces it, and the file surface already has a home ordered by role (`2.32`, `G1`, `G12`) | `2.32` |
| D17 | A surface-level document-type table, or a tab per document type | `document_types` already answers what applies, so a surface that repeats it drifts the first time a command accepts another type; a tab per type duplicates `reload_document`, leaves no editing page while no document is open, and makes the tab strip depend on the selection (`G1`, `G5`, `G7`, `G11`). Hiding itself is NOT rejected: what a surface states is how much room a refusal deserves (`2.41`), and the framework hides only a refusal about which document is open (`ADR-2026-12-08`) | `2.32`, `2.41` |
| D18 | One `add_collision` that inspects the current document type and picks the owner semantics and the transaction inside the command | The adopted shape is one command for both types too, but the TYPE must not be read: the two documents share `RoboticsDocument`, and the family already answers type-specific edits without the caller naming one (`reload()`, `applyJointValues()`). A command that `dynamic_cast`s to a concrete document would branch on a type (`C27`), and it would duplicate the family answer the next time an owner joins (`G9`). The adopted form is in `2.33`: the command states `owner` in the current document's vocabulary and calls the family virtual | `2.33`, `C27` |
| D19 | A common base class over `vn::Object` for `Link` and `RigidObject`, holding the name, the base frame and the `RigidBody` | `SceneObject` already derives `vn::Object`, so a second `Object` base under `Link`/`RigidObject` is a diamond with two subobjects and an ambiguous `getType()` - the metatype model `obj_cast` relies on one; virtual inheritance would move layout and ABI (`G10`). The class would also have to invent ONE parent relation and ONE lifetime for two different facts (a definition member in a kinematic chain vs a scene instance in the workcell tree), which `G14` forbids. The admissible form is a pure interface without an `Object` base, which landed as `workcell/IRigidBody.hpp` (`2.33`) | `2.33` |
| D20 | Putting the product's dock toggles on the shell's page of that name, or giving the window two pages with one name | The shell's page is the render pipeline and its shading switches, so a product's dock among them reads one page as two subjects - which is what the first form of `2.39` did and what the correction undid; two pages stating "View" make the window name one word twice. The adopted form gives each page one subject: the shell's is titled `Render`, the product's `robotstudio.tab.view` is titled `View` (`2.39`) | `2.39` |
| D21 | Giving every registered command a ribbon entry, and building another page because the entries do not fit | The registered list is the palette's subject; a surface states the entries its SUBJECT needs, so an entry for a command whose subject already offers it is a second path to one act (`G1`), and every entry is a promise the page can keep (`G12`). Under the rule this product's editing page holds three entries, so "the page is full" cannot justify another page - the argument a tab per document type was built on, which `D17` already rejects (`2.40`) | `2.40` |
| D22 | A `role` field on `Link` for a scanner's cameras and projectors | The model already carries the parts, and each part names the frame it hangs from; a second field would be a copy that starts empty for a loaded package and drifts on a rename. The reference builder derives the role the same way (`2.46`, `G1`, `G13`) | `2.46` |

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
| T9 | The scene object tree and scene-object-info panels follow `currentChanged`, `changed` and `selectionChanged`, list a scene's objects under the world root row with the selected row (a device document states that it has no object tree), and read the document's counts | GUI suite `TheSceneObjectTreePanelListsTheSceneAndDrivesTheView`, `TheStructurePanelIsASceneSurface`, `TheSceneObjectInfoPanelReadsTheDocumentAndTheSelection` |
| T10 | A scene joint release dirties once; a device document shows why it has no joint values, and its document write stays view state and re-poses the nodes it already had | GUI suite `TheTeachingPanelTeachesOnlyAScene`, `TheTeachingPanelDirtiesASceneBecauseItsPackageStoresThePose`, `AStandaloneDeviceIsPosedAsViewStateWithoutDirtyingIt` |
| T11 | Ribbon and Backstage bind the declared command names only | GUI suite ribbon/Backstage policy test |
| T12 | The installed layout is `RobotStudio` + `plugins/vine/robotstudio` + the `RobotStudio` package | CTest installed-layout smoke |
| T13 | A new definition is valid with one base link, and `addLink` returns a definition with the link, its joint, the axis, limits and offset, while the live definition is untouched | headless kit suite `ANewDeviceStartsWithOneBaseLink`, `ALinkIsAppendedWithTheJointThatCarriesIt` |
| T14 | A refused link edit (duplicate link / joint name, unknown parent, empty name, second base link, axis-less movable joint) answers a reason and leaves the live definition unchanged | headless kit suite `ARefusedLinkEditAnswersAndChangesNothing` |
| T15 | The `device` type creates a document whose list and information panels show the base link; `add_link` grows it from a name, a parent link and a joint kind, dirties the document, the list holds exactly one row per link (no joint row) and the panels show the new link with the joint's default axis | GUI suite `ANewDeviceStartsWithOneBaseLinkAndTheLinkPanelsFollowIt`, `TheAddLinkCommandGrowsTheDefinitionAndThePanelsSeeTheNewLink`, `TheLinkPanelsFollowThePictureSelection` |
| T16 | A rename/removal refuses the base link, a link with children, a taken name and an unknown name; a successful removal takes its carrying joint with it | kit suite `RenamingALinkKeepsItsJointAndRefusesATakenName`, `RemovingALinkTakesItsJointAndRefusesTheBaseAndAParent` |
| T17 | A joint edit rewrites axis, limits and the XYZ/RPY pose, refuses a zero axis and a multi-DoF joint, and detects a no-op | kit suite `AJointEditRewritesPoseAxisAndLimitsAndDetectsANoOp`, `AJointWithTwoDegreesOfFreedomCannotBeStatedByOneSpec` |
| T18 | A definition install keeps the surviving joints' pose; the teaching panel gives an unbounded joint its type's range in a scene and drops the rows of a device that leaves it; the information panel's rename reverts a refusal; a dirty document with a source refuses to close | GUI suite `RenamingALinkKeepsThePosedJoints`, `TheLinkInfoPanelRenamesThroughTheCommandAndRevertsARefusal`, `TheTeachingPanelGivesAnUnboundedJointTheEditorsRange`, `RemovingALinkRefusesAParentAndDropsAStaleSelection` |
| T19 | `mountObject` reads a null frame as the world, answers `changed == false` for the same parent and refuses a cycle; `readRigidObject` answers the object (argument name or file stem) or a reason | headless kit suite `MountingReadsTheWorldFrameAndDetectsANoOpAndACycle`, `ReadingAMeshFileNamesTheObjectOrAnswersWhyNot` |
| T20 | The object tree panel renames, mounts and removes through the commands: a selection names the object, a taken name is refused, a removed object drops its row and selection, and Import adds one rigid object under the named parent | GUI suite `TheStructurePanelRenamesAnObjectThroughTheCommandAndKeepsARefusal`, `TheStructurePanelRemovesTheRowItWasAskedAndDropsTheSelection`, `TheMountCommandReParentsTheSelectedObjectAndRefusesACycle`, `ImportingAMeshThroughTheCommandAddsOneRigidObject` |
| T21 | Removing an object rebuilds the scene state and a surviving device keeps its pose | GUI suite `ASceneStructureEditKeepsThePosedDevice` |
| T22 | A used material is refused for removal and an unused one is removed; a taken/empty/out-of-range add is refused; recolouring replaces the shared object, rebinds its visuals and leaves the live material untouched; a non-colour material is refused | headless kit suite `AUsedMaterialIsNotRemovedAndAnUnusedOneIs`, `AMaterialIsAddedWithItsNameColourAndUniqueName`, `RecolouringReplacesTheSharedMaterialAndRebindsItsVisuals`, `RecolouringAMaterialThatIsNotAColourMaterialIsRefused` |
| T23 | The material panel lists the fixture's library with usages and swatches, adds, recolours and removes through the commands, refuses a used removal, and stays read-only for a scene instance | GUI suite `TheMaterialPanelAddsRecoloursAndRemovesThroughTheCommands`, `TheMaterialPanelsAreReadOnlyForASceneInstance` |
| T24 | An assignment rebinds only the addressed visual (name and object) and leaves the live definition untouched; re-stating a settled binding is a no-op, a name without its object is repaired, and an unknown link / index / entry or an empty name is refused | headless kit suite `AVisualMaterialAssignmentRebindsOnlyThatVisual`, `AVisualMaterialAssignmentIsANoOpOrARefusal`, `AVisualThatNamesAMaterialWithoutResolvingItIsRepaired` |
| T25 | The link information panel lists the fixture link's visuals, assigns another library entry through the command, dirties the document once and shows the new entry; a scene instance's table is read-only and assigning changes nothing | GUI suite `TheLinkInfoPanelAssignsAMaterialToALinkVisual`, `TheMaterialPanelsAreReadOnlyForASceneInstance` |
| T26 | A re-parented link hangs from the new parent through the SAME carrier joint (name and placement untouched) and the live definition is untouched; the base link, a descendant, the link itself and an empty/unknown name are refused, and the current parent is unchanged | headless kit suite `AReparentedLinkHangsFromItsNewParentAndKeepsItsCarrierJoint`, `ReparentingRefusesTheBaseLinkACycleAndANonOp` |
| T27 | `set_link_parent` re-points the carrying joint at the named parent; a descendant, an unknown name and the base link are refused without dirtying the document, a legal move installs once, and the link information panel states the parent as a fact and dispatches nothing (`3.14`) | GUI suite `RobotStudioTest.TheSetLinkParentCommandReparentsAndRevertsACycle` |
| T28 | Every catalogue row builds the kind it states (one base link, no joints), ids and kinds are unique, an unbuildable kind is absent, and `create_device kind=<id>` creates and selects a document of that kind with no source; a kind outside the declaration is `InvalidArguments` | kit suite `EveryBuildableKindIsOneCatalogueRow`; GUI suite `CreatingADeviceStatesItsKind`, `EveryDeviceKindHasAWordAndOnlyBuildableKindsAreOffered` |
| T29 | `create_scene` creates and selects an empty, unnamed-source scene whose workcell has no objects, and the removed scene has no source until it is saved | GUI suite `CreatingASceneStartsAnEmptyWorkcell` |
| T30 | A device states `.rsdev` as its only save format and a scene `.rscell`; a save-as to a loose form is refused and records nothing; a save-as to the package writes it, records it and clears dirty; `save()` then writes back to that file | GUI suite `ADocumentSavesAsAPackageAndKeepsThatFileAsItsSource` |
| T31 | The kit's two save lists name only the product packages (`.rsdev` for a device, `.rscell` for a scene), so the writer and a save-as picker read one answer | headless kit suite `TheSaveFormatsAreThePackageAndNotTheReadOnlyLooseForm` |
| T32 | The chain walk answers the base first with no carrier, then each link with the joint that carries it and the index of the link that joint hangs from; a branch renders each subtree before its next sibling; a link no joint carries answers null from `carrierJoint` | headless kit suite `TheChainNamesEachLinkWithTheJointThatCarriesIt`, `AChainShowsEachLinkSubtreeBeforeItsNextSibling` |
| T33 | A docked panel is not floating and a second panel on a side is a tab; closing hides a panel and keeps its side; restoring both rebuilds the group; a toggle follows its panel both ways | `GuiTest.DockPanel*`, `GuiTest.DockPanelToggles_FollowThePanelTheyToggle` (`appfw-dock-panels.md` 8) |
| T34 | Both open verbs read their file on a worker, open through the payload registry and select the document; `reload_document` adopts each type's source, clears dirty, keeps the same document, and answers `NotApplicable` without a source or for a foreign document | GUI suite `OpeningADeviceThroughTheCommandReadsTheFileAndSelectsIt`, `OpeningASceneThroughTheCommandReadsTheFileAndSelectsIt`, `ReloadingADocumentAdoptsItsSourceForBothTypes`, `ReloadingADocumentWithoutASourceIsNotApplicable` |
| T35 | A teaching row states a revolute joint in degrees and still writes the model's value, an entry reaches a value the slider's step cannot, a wheel over a row changes nothing, and a held arrow key writes once | GUI suite `TheTeachingPanelStatesARevoluteJointInDegrees`, `AValueTypedIntoATeachingRowIsWrittenExactly`, `ScrollingOverATeachingRowDoesNotPoseTheScene`, `ATeachingKeyBurstWritesTheSceneOnce` |
| T36 | A scene whose motion device states no degree of freedom says there is no movable joint, and has no row | GUI suite `ASceneWithOnlyFixedJointsSaysThereIsNoMovableJoint` |
| T37 | The link facts and the form state one joint in one unit; an interval stated backwards is stored ordered and stays bounded; an untouched component keeps the definition's exact value; a link with no joint offers no Joint page | GUI suite `TheLinkFactsAndTheLinkFormStateOneJointInOneUnit`, `TheBaseLinkShowsNoBlankJointPage`; headless kit suite `AnInvertedLimitPairIsTheSameIntervalStatedBackwards` |
| T38 | A typed link name survives another surface's content edit while the fact row still states the definition | GUI suite `TheLinkInfoPanelKeepsATypedNameWhileTheDefinitionChanges` |
| T39 | Every button on the Edit tab - including one per panel - and every entry on the Backstage New, Open and Save pages carries the product's own icon, and every panel picture resolves in the product's resource; the tab states no creation or save action | GUI suite `RobotStudioRibbonTest`: `EveryButtonOnTheEditTabCarriesAnIcon`, `EveryPanelToggleCarriesItsPanelsPicture`, `EveryPanelPictureResolves`, `CreatesAndSavesNothingOnTheRibbon`; `RobotStudioBackstageTest`: `EveryEntryOnTheNewPageCarriesAnIcon`, `EveryEntryOnTheOpenPageCarriesAnIcon`, `TheSavePageStatesTheWriteHalfAfterOpen`, `AHiddenWriteCommandLeavesNoSavePage` |
| T40 | The Link and Object groups are absent while no document is open and while the other document type is open, present for their own type, and come back when it is current again; the Document group stays in every state | ribbon suite `ATypeBoundGroupIsHiddenUnlessItsOwnDocumentIsOpen` |
| T41 | A link's collision geometry is appended from a built shape and an extrinsic-XYZ placement, the live definition is untouched, the read half states what the create wrote, a missing/non-positive dimension / unknown link / out-of-range removal is refused, and removal drops exactly that index; a scene rigid object takes a geometry through the same rule and a device name is refused; the same shape appended to the visual slot and removed leaves the collision list alone | headless kit suite `ALinkCollisionBodyIsCreatedFromOnePrimitiveAndRemovedByIndex`, `ASceneRigidObjectTakesCollisionBodiesAndADeviceIsRefused` |
| T43 | The create table's rows are keyed by their model descriptors and each answers its own token, builder and shape; a stored `TriangleMesh` is the mesh row, a table row with no dimensions states no size, and a model class the table does not offer has no row or token | headless kit suite `EveryGeometryKindIsOneRowAndTheModelClassIsItsIdentity` |
| T42 | The link information panel creates a collision body through the command, dirties the document once, shows its shape / size / offset / rotation in the table, selects the created row and removes it again; a scene instance's table and form are read-only | GUI suite `TheLinkInfoPanelCreatesAndRemovesCollisionBodies`, `TheMaterialPanelsAreReadOnlyForASceneInstance` |
| T43 | One `add_collision` / `remove_collision` serves both document types: on a scene the selected rigid object receives the body, the document dirties once and the body is removed by index; a selected device is refused with a sentence instead of editing geometry its definition owns | GUI suite `TheCollisionCommandEditsBothDocumentTypes` |
| T44 | A document that draws no geometry (a new device's one base link, an empty scene) still shows its root frame as a view-owned coordinate-frame marker: the marker is the scene root's decoration, `geometryCount()` stays 0, and the document stays clean | GUI suite `ANewDeviceShowsItsBaseFrameInsteadOfABlankPicture`, `AWorkcellWithNoObjectsShowsItsRootFrame` |
| T45 | Every document's picture declares the axis-gizmo overlay and the default style shows it, so the bottom-left world-orientation gizmo is part of the picture rather than something the host must remember to enable | GUI suite `ThePictureCarriesTheCornerAxisGizmo` |
| T46 | A rewrite keeps one row of a body and leaves its neighbours in place, a visual keeps its material, the same geometry again answers `changed == false`, and a committed panel field rewrites the selected row in place (kind included) | kit suite `AReplacedBodyKeepsItsRowAndAVisualKeepsItsMaterial`, `ASceneObjectBodyIsReplacedInPlace`; GUI suite `TheCollisionPageEditsTheSelectedRowInPlace`, `TheLinkInfoPanelCreatesAndRemovesCollisionBodies` |
| T47 | End-effector mode answers six pose rows per device in the world frame by default, states a position in millimetres and a rotation in degrees, and restates the same pose in another scene frame | GUI suite `TheTeachingPanelEndEffectorModeShowsPoseRowsPerDevice`, `TheTeachingPanelRestatesThePoseInAnotherReferenceFrame` |
| T48 | A pose commit solves IK, lists the solutions, applies the nearest one and dirties the scene | GUI suite `TheTeachingPanelSolvesThePoseItsRowsState` |
| T49 | `Go Home` writes the stored home, and `set_home` stores the current configuration; both act on the selected motion device and go through the one pose write | GUI suite `TheTeachingPanelGoesHomeAndStoresAHome` |
| T47 | A device joins a scene as an object the workcell owns and poses, a taken name is refused without changing the cell, and the command reads the package on a worker, mounts by name and selects what it added | kit suite `ADeviceJoinsASceneAndATakenNameIsRefused`; GUI suite `ImportingADeviceThroughTheCommandAddsOneRobotToTheScene`; ribbon suite `TheObjectGroupIsWhereTheSceneIsAssembled` |
| T48 | The panel toggles live on the product's own View page, in one group per panel subject, which follows the editing tab; neither the editing tab nor the shell's render page carries them | ribbon suite `EveryPanelToggleCarriesItsPanelsPicture`, `APanelGroupWithNoPanelIsNotAdded`, `TheProductStatesItsOwnViewPageAfterTheEditingTab` |
| T49 | The ribbon creates a link but does not remove one: creation has nothing to click yet, while removal names an existing link and stays on the link list's menu and the link information panel | ribbon suite `TheLinkGroupCreatesAndDoesNotRemove` |
| T50 | A refusal the open document can outlive keeps its entry: with no document, Reload stays on the page, disabled, with the framework's sentence under its description | ribbon suite `ARefusalTheDocumentCanOutliveKeepsItsButtonAndExplainsItself` |
| T51 | A dirty document's close asks, and the answer decides: cancel keeps it open and dirty, discard closes it without a write, save writes and lets the close happen, and a failed write keeps it open | GUI suite `ACancelledCloseQuestionLeavesTheDirtyDocumentOpen`, `ADiscardedCloseQuestionLetsTheDirtyDocumentCloseWithoutWriting`, `TheSaveAnswerIsTheWritesOwnOutcome` |
| T52 | A quit asks every unsaved document once and never the clean ones, a cancel keeps the application open, and a command acting on a document refuses the quit before any content question | GUI suite `AQuitAsksEveryDocumentThatCannotCloseSilently`, `ACancelledQuitQuestionKeepsTheApplicationOpen`, `AQuitRefusesWhileACommandActsOnADocument` |
| T53 | Every document's picture declares the frame-rate readout and the default style shows it, and the chain the control builds carries that pass enabled - so the number is part of the picture, drawn per area | GUI suite `ThePictureCarriesAFrameRateReadout` |
| T54 | A coordinate is a scene object of its own kind: `addCoordinate` mounts it on a frame, the workcell's tree answers its parent, and an empty name, a taken name and a foreign mount frame are refused without changing the scene; the command adds one, selects it, dirties the document once and the tree and properties panel state its kind; a saved workcell round-trips it through `<obj type="coordinate">` | headless kit suite `ACoordinateIsASceneObjectWithOnlyItsNameAndPose`, `ACoordinateRefusesAnEmptyNameATakenNameAndAForeignMount`; IO suite `ACoordinateRoundTripsAsASceneObjectWithNoBody`; GUI suite `CreatingACoordinateThroughTheCommandAddsAReferenceFrameToTheScene` |

| T55 | A joint row is captioned by its ordinal inside its device (`DoF 1`, `DoF 2`, ...) and each device numbers its own rows from one; a scene holding more than one device gives every group the rule that separates it from the next, and a scene with one device gives none | GUI suite `TheTeachingPanelNumbersEachDevicesRowsFromOne`, `TheTeachingPanelGivesAnUnboundedJointTheEditorsRange` |
| T56 | Every row on screen states its value in one column width, so a pose group's millimetres and its degrees line up; the mode and reference-frame pickers are closed by the rule above the rows, which a device document (no rows) does not show | GUI suite `TheTeachingPanelEndEffectorModeShowsPoseRowsPerDevice`, `TheTeachingPanelTeachesOnlyAScene` |
| T57 | The product's input form presents the request's rows in declaration order, lists the open workcell's objects under the framework's unset entry, and answers `--input`, `--name` and `--parent` with the values on screen | GUI suite `TheInputFormAsksForTheFileTheNameAndTheMount`, `TheInputFormAnswersOnlyTheRowsTheRequestNames` |
| T58 | A blank optional name and the unset row send no token, so the command's own "file's stem", "package's name" and "world frame" rules decide; a required name left blank keeps the form open with the framework's sentence, and closing it answers a cancel | GUI suite `TheInputFormLeavesBlankFieldsToTheCommand`, `TheInputFormKeepsARequiredNameBlankFromAnswering`, `ImportingADeviceThroughTheCommandAddsOneRobotToTheScene` |
| T59 | A joint row's drag poses the scene on every move - the state holds the dragged configuration and the picture re-poses - while the document stays clean and announces no content change; the release is the gesture's one content change | GUI suite `ATeachingDragPosesTheSceneLiveAndWritesOnceWhenTheHandLetsGo`, `ATeachingKeyBurstWritesTheSceneOnce` |
| T60 | The Pose panel states the selected object's pose in the chosen reference frame, writes one content change per finished field with the kit composing it into the parent frame, restates without writing when the reference changes and keeps that frame across the content change, returns to the selection-time pose with Reset and to the accepted pose after Ok, and a device document states that it has no scene object | GUI suite `ThePosePanelPlacesTheSelectedObjectInAReferenceFrame`, `ThePosePanelStatesWhyADeviceDocumentHasNoPose`; kit suite `ASceneObjectIsPlacedInAReferenceFrame`, `APoseStatedInAMovingFrameIsReadAtTheCurrentState` |
| T61 | `setMetadata` stores every field (timestamps included), an identical value answers `changed == false`, `setAdditionalParameters` stores the map and refuses an empty key without changing anything, and `MotionDevice::init()` applies the recorded solver: a Pieper chain installs as Pieper, a chain the analytic solver cannot use falls back to the iterative one | kit suite `AMetadataEditStoresEveryFieldAndDetectsANoOp`, `ARecordedIkSolverIsAppliedWhenADefinitionIsInstalled`, `AdditionalParametersAreWrittenAsOneMapAndAnEmptyKeyIsRefused` |
| T62 | The device information page edits a definition through the document verb (one content change per field, the document dirty, an untouched field preserved), applies the solver choice to the installed kinematics, writes and restates the parameter table with a duplicate key refused, and changes nothing for a scene instance | GUI suite `TheDeviceInformationPanelEditsTheDefinitionThroughTheDocument`, `TheDeviceInformationPanelIsReadOnlyForASceneInstance` |
| T63 | A scanner starts from the catalogue as one base link with no part; a link takes `Camera` and then `Projector` (the other part is cleared and the numbers the frame stated are kept), clearing removes the part and its numbers, the base link and an unknown link are refused, the pinhole spec round-trips and answers `changed == false` unchanged with the calibration following the design, the measurement volume stores one named origin frame and three planes (an unknown frame refused), and a device that is not a scanner refuses every scanner verb | kit suite `AScannerStartsFromTheCatalogueWithAnEmptyRig`, `AScannerLinkTakesOneOpticalRoleAndTheBaseTakesNone`, `APinholeSpecIsOneValueAndANoOpStaysUnchanged`, `ARoleSwitchKeepsTheNumbersTheFrameAlreadyStated`, `OneReadStatesARoleAndTheNumbersItSeesWith` (the combined read agrees with both single-fact reads, and states nothing for the base link, an unknown link and a non-scanner), `AScannerMeasurementVolumeIsOneValueWithANamedOriginFrame`, `AScannerPackageRoundTripsItsRig` (a saved package reads back its role, numbers and volume, with every part bound to its frame); GUI suite `TheOpticsPageGivesAScannerLinkACameraRoleAndItsNumbers`, `TheOpticsPageIsNotOfferedForADeviceThatIsNotAScanner`, `TheDeviceInformationPanelWritesAScannersMeasurementVolume` |

## 9. Status and Evolution

### 9.1 Current Status

Batch 1 is landed: `src/apps/robotstudio/` holds the kit, the GUI front end and the content plugin; the plugin registers
`device` and `scene` with four openers, the three file commands, the Robot ribbon tab and the Open Backstage page. The
headless suite drives the kit with no `vn::Appfw` on its link line.

Batch 2 is landed: both documents derive `RoboticsDocument` and answer one `SceneSource`; `sceneFromSource` is the only
robotics-to-graphics walk; `SceneRenderView` is registered for both type ids, picks an object, highlights it, frames it
and keeps visibility as view state.

Batch 3 is landed: the three panels (`robotstudio.dock.structure` / `.properties` / `.joints`; the joint dock is `.teaching` since batch 10) follow the current
document and its view on one base; the joint panel writes a device's pose through the document, which re-poses the
view's existing nodes, and a scene's through one committed edit, because its package stores joint values.

Batch 4 is landed: the device builder's surface. The `device` type has a create factory (a definition from one base
link), `add_link` appends a link and its joint through a new complete definition (`2.16`), and the two builder panels
(`robotstudio.dock.links` / `.link_info`) show the chain and the selected link (`2.17`). The panel classes are named
after their subject, following the reference tool and the MeshStudio product.

Batch 5 is landed: the link-level edit surface (`2.18`, `F15`). `rename_link`, `remove_link` and `set_joint` edit a
complete new definition through the kit's base/child/name/type rules; the link list carries Add link and Remove link
in its context menu, and the link information form states the link name and the joint's axis, limits and pose. The
install carries the surviving joints' pose by name and clamps it to their new limits, the joint panel rebuilds on the
joint objects a definition edit replaces and gives an unbounded joint its type's editor range (that rebuild rule left
with the device-document arm in batch 10), and the source-aware
`canClose()` rule of `C10` is implemented. Re-wiring a link, editing a link's geometry or materials, the device
metadata and undo remain backlog (`RS1`, `RS2`, `RS3`); a close prompt is still `RS9`.

Batch 6 is landed: the scene object edit surface (`2.19`, `F16`). `add_rigid_object` reads a mesh through
`kit::readRigidObject` on a worker and installs it, `rename_object` / `mount_object` / `remove_object` edit the
workcell through the kit's rules, and the structure tree's context menu dispatches all four. A structure edit rebuilds
the scene's state and restores the surviving devices' pose by name, so removing one object cannot corrupt another
device's pose (`P10`). Materials and multi-DoF joints remain backlog.

Batch 7 is landed: the material library (`2.20`, `F17`). `add_material`, `set_material_color` and `remove_material`
edit a device definition through the same draft; a removal is refused while a link visual uses the entry, and a recolour
copies the shared `ColorMaterial` and rebinds every visual, because `DeviceData::clone()` shares the material object
(`P11`). The sixth dock shows the library with its usage counts and a swatch, and is read-only for a scene instance.
Assigning a material to a visual and multi-DoF joints remain backlog.

Batch 8 is landed: the visual material assignment (`2.21`, `F18`). `assign_visual_material` binds one visual of one
link to a library entry through the same draft, writing both the name a package round-trips and the object a draw uses
(`C21`); a visual that already names and resolves the entry is unchanged, and one that carried only the name is
repaired. The link information panel's Visual tab lists the shown link's visuals and dispatches the command for the
selected row, and is read-only for a scene instance. Shape/collision edits, the device metadata
and multi-DoF joints remain backlog (`RS1`).

Batch 9 is landed: link re-parenting (`2.22`, `F19`). `set_link_parent` re-points the joint that carries a link at
another parent link through the same draft, so the joint object and its placement survive and the subtree moves with it;
the kit refuses the base link and a parent inside the link's own subtree, and the link information form's parent row
states the edit. Editing a visual's shape, the device metadata and multi-DoF joints remain backlog (`RS1`).

Batch 10 is landed: the teaching panel (`3.8`, `F7`). The joint dock becomes `robotstudio.dock.teaching`, titled
`Teaching`, a SCENE-ONLY surface: it shows one slider per degree of freedom of the scene's motion devices and keeps
the rows it already has when a write changes only their values (`P8`); a device document shows the sentence that
teaching poses a scene and a device definition stores no joint values, because building a device never jogs it
(`2.11`). The rebuild follows the device SET rather than a device's joints, since a scene's edits replace neither.

Batch 11 is landed: creation (`2.23`, `2.24`, `F20`, `F21`). `kit::deviceKinds()` is the closed table of buildable
kinds (id, `DeviceKind`, factory; a scanner is absent until its own factory exists, `RS10`), and the definition's
kind is chosen at creation. The `device` type declares `kind` as its creation choice and `create_device` binds it;
the `scene` type gains a create factory (an empty named workcell) and `create_scene` binds it. Both create through
`DocumentManager::create(DocumentCreation)`, the shell's `open_document` keeps working with the same declaration's
defaults, and the New menu binds one entry per catalogue row with its kind fixed. The kit's ABI moves to `3u`.

Batch 12 is landed: saving (`2.7`, `F22`). Each document has one write path - `save()` is `saveAs(source())` - and
`saveExtensions()` states the package the kit's two new save lists name, so a save-as picker and the kit's writer
cannot disagree. The Edit tab's Document group binds the shell's `save_document`, `save_document_as` and
`reload_document`, which is the last leg of the create → open → edit → render → save chain the product exists for. The
kit's ABI stays `3u`: `deviceSaveExtensions()` / `workcellSaveExtensions()` are additive functions.

Batch 13 is landed: one chain walk and one view answer (`2.10`, `2.25`). `kit::deviceChain()` is the single traversal
both chain surfaces build their rows from, and `kit::carrierJoint()` the single "which joint carries this link" the link
information panel and the command support ask; both panels' own recursive walks, their two `has_parent` base-link scans
and two carrier scans are gone, and `Device::baseLink()` - the model's own answer, previously without a consumer - is
what the walk starts from. The framework gained the one answer to "which document host belongs to this window"
(`MainWindow::centralDocumentHost()`), so `gui::resolveCommandTarget()`, this product's panels and MeshStudio's structure
panel stop walking the docking layout themselves; a panel then asks the host the question it actually has
(`findView(document)`), not "the view on screen now".

Batch 14 is landed: the window opens with its panels hidden, and they can come back (`2.26`, `F23`). The framework
stopped creating a pane floating and docking it afterwards - the layout library's tab group adopts only a pane's client
widget, so the container (a tool window) stayed outside the dock tree and a window of docked panels started as a stack
of floating boxes; `addPanel()` now decides the position and the neighbour before the pane exists. On top of that
one rule, closing a panel HIDES it (`collapse()`, keeping identity, content and side) and `expand()` docks it back into
its side's tab group, `isOnScreen()` / `dockArea()` / `onScreenChanged` state the pane's visibility, and
`DockPanelToggles` is the one toggle-per-panel surface (`appfw-dock-panels.md`). This product docks its eight panels and
collapses them all, and the product's View page is the way back.

Batch 18 is landed: the document family owns its format rules (`2.27`). `RoboticsDocument` now states the identity
(name, type id), the one `State` and the one save/reload contract once; `DeviceDocument` and `WorkcellDocument`
implement only their format's write, save list and read. `reload_document` stopped branching on a type id and calls
the family's `reload()`, and the two open verbs share one worker-read/install recipe (`OpenRobotFile.hpp`) and one
file-parameter shape. The product's type set is one list (`kRoboticsDocumentTypeIds`), which the view registration
and the reload command read, so a third type joins the list instead of editing those surfaces. The private
vocabulary was unified in the same pass: `RobotDocument` / `SceneDocument` / `RobotRenderView` / `RobotSceneBuild` /
`RobotDocumentTypes` / `RobotOpeners` / `RobotPayloads` became `RoboticsDocument` / `WorkcellDocument` /
`SceneRenderView` / `SceneBuild` / `RoboticsDocumentTypes` / `DocumentOpeners` / `DocumentPayloads`, and
`buildRobotScene` / `reposeRobotScene` became `sceneFromSource` / `reposeScene` (`9.3`). Opening and reloading gained
their first GUI cases (`T34`).

Batch 19 is landed: the panel layer's shared shapes (`2.28`). `FactRow` is the one caption/value row the two fact
panels and the structure readout are built from, so the hide-when-empty rule, the row construction and the
translated-caption lookup exist once. `LinkEditForm` moved into its own header and the string spellings moved out of
`PanelBase` into `ProductText.hpp`, so each header states one class and the panel base carries only the
follow/resolve/run plumbing. The link information panel reads the joint value from the document's `state()` instead
of walking a scene source for it. No behaviour changed: the same 35 GUI cases and the kit suite stay green, and the
kit ABI stays `3u` (plugin-private headers only).

Batch 20 is landed: the two panels' input layers (`2.29`, `2.30`, `2.31`). `JointUnits.hpp` is the product's one unit
vocabulary - a revolute degree of freedom in degrees, a prismatic one in millimetres - and a teaching row became
`JointSlider`: the joint's caption, its limits and its value in that unit, a coarse slider beside an EXACT number
field and a `−`/`+` step, so a value the step cannot reach is typed rather than dragged. `WheelGuard` stops a scroll
from editing a control it passes over, and a write happens once per gesture - a finished entry, a release, one
keyboard burst - instead of once per key repeat. `LinkInfoPanel` resolves its subject (device, link, editability) on
every refresh and states its reason: a view-state refresh rewrites facts only, a content change moves the baseline and
keeps a draft, and only a different link fills the form again; Apply writes back only the fields the user changed, and
the kit orders a limit pair stated backwards. The teaching panel reads each row's range from the joint it walks
(`isBounded()`), scrolls its rows, separates "no motion device" from "no movable joint", and offers no Joint page for
a link that hangs on no joint. The kit ABI stays `3u`: `setJoint` changed what it STORES for an inverted pair, not the
struct it carries (`9.3`).

Batch 21 is landed: the builder's two statements about a link (`3.13`, `3.15`). The link list shows one row per link and
the joint that carries it as the nesting edge, so a link is named once and the column that states a kind states the
link's (`RS16`); `add_link` states a name, a parent link and a joint kind, and an empty parent falls back to the
selected link, else the base link, rather than "the last link" - the joint's axis, limits and pose stay `set_joint`'s
facts, which is what `D15` rejected. The command's declared parameter set is the public surface that changed: `axis`
and `offset` are gone, and a script that stated them states them with a `set_joint` after the create. No kit type,
signature or enum width moved, so the ABI stays `3u`.

Batch 22 is landed: the file surface and the product's icons (`2.32`, `3.9`). New left the ribbon for a Backstage
page of its own (role `New`, one entry per catalogue kind, then the workcell), and the Edit tab is now only what an
open document can be told - reload it, add or remove a link, bring a panel back; `save_document` and
`save_document_as` left the ribbon, and the write is the Backstage's Save page today (batch 41). The product gained
its own icon set (`res/robotstudio.qrc`, `/robotstudio/icons`), one picture per command, and the GUI suite pins that
every ribbon button and every Backstage entry carries one and that the two link actions differ; `save.svg` and
`save_as.svg` were deleted with their last consumer. The kit ABI stays `3u`.

Batch 24 is landed: the rule the ribbon already obeyed is stated and pinned (`2.32`, `D17`). Nothing in the product
filters a surface by document type: the entry keeps its place, the framework's availability disables it and appends
"does not apply to a \"scene\" document" to its tooltip, and the GUI suite now pins that it disables, explains itself
and returns when the device is current again (`T40`). No product code changed - one design rule, one rejected option
and one acceptance. The kit ABI stays `3u`.

Batch 25 is landed: the last surface without icons (`2.26`, `appfw-dock-panels.md` 2.6). A panel now states its own
picture (`DockPanel::setIcon()`, PImpl so no SDK layout moved) and `DockPanelToggles` shows it on the button that names
the panel; the product's six paths live in `PanelIcons.hpp`, one spelling read by the install and by the suite that
requires each one to resolve. Six icons joined `res/robotstudio.qrc`, and two GUI cases pin that a panel's picture
reaches its toggle, that a panel without one gets none invented, and that the Panels group's buttons carry theirs. No
kit change, so the ABI stays `3u`.

Batch 26 is landed: the link information panel's layout and collision bodies on both document types (`2.33`, `2.34`,
`F24`). The panel is one identity strip (`LinkIdentityForm`) above four pages, with the joint's fields on the Joint page
(`JointEditForm`) and the collision table, Remove verb and creation form (`CollisionEditForm`) on Geometry; a scene
instance disables every form and says why once, and an empty table states that it is empty. The UMIFICATION IS THE BODY:
`kit/CollisionEdit.hpp` states `CollisionShape` / `CollisionSpec` / `collisionSpec()` and the one body rule
(`addCollisionBody` / `removeCollisionBody`) against a `RigidBody`; the owner wrappers (`addLinkCollision` for a definition,
`addObjectCollision` for a workcell) only resolve an owner and install what its container needs. ONE command pair
`add_collision` / `remove_collision` declares both document types and calls `RoboticsDocument::addCollision()` /
`removeCollision()`, which `DeviceDocument` (install a new definition for a link) and `WorkcellDocument` (commit one
content change for a `RigidObject`) implement - the command never reads a type, the same shape `reload_document` has. The
panel's `owner` argument is a link name in a device and a scene object name in a scene; empty means the selection, and the
family answers "that one cannot carry a body" with a sentence. `LinkEditForm` was split into the three subject forms, so
each header states one class (`G12`). The kit ABI stays `3u`: the collision vocabulary is additive.

Batch 27 is landed: the body owner seam (`2.33`). `workcell/IRigidBody.hpp` states the body's visual/collision
interface; `Link` and `RigidObject` implement it and own their two lists, and the `RigidBody` value type plus the
owners' `body()` accessor are deleted - a link and a rigid object ARE their body, so there is one way to reach
geometry. Every consumer follows: the kit's `addCollisionBody` / `removeCollisionBody` take an `IRigidBody&` (kit ABI
`4u`), `SceneBuild`'s visual walk takes the interface, the panels, the summaries and the IO read `visuals()` /
`collisions()` directly, and `urdf2vine` follows. Each owner gains the interface's vtable pointer, so the
`vn::RoboticsCore` class layout moves once (`G10`); the base-frame accessor joins with `RS5`'s first posed-body
consumer.

Batch 30 is landed: one edit rule and one vocabulary behind the collision verbs (`2.33`, `F24`). `DeviceDocument`
gained `applyDefinitionEdit()` - the device counterpart of the scene's `applyContentEdit()` - so a definition edit's
refusal / no-op / install rule is stated once, and `addCollision()` / `removeCollision()` became two-line wrappers
over it instead of repeating that rule. The three copies of the kit-result mapping (`installEdit`, `sceneEditResult`,
`collisionEditResult`) became one (`commands/EditSupport.hpp`), which every definition, scene and collision command
now shares. The primitive's token moved into the kit (`collisionShapeName()` / `collisionShapeFromName()` /
`collisionShapes()`): the command's `shape` choice list and its default, the panel's dispatch and the kit test read
that one spelling instead of restating "box" / "cylinder" / "sphere". Adding functions does not bump the kit ABI, which
stays `4u`; no behaviour changed.

Batch 31 is landed: a geometry is a shape and a placement (`2.33`, `2.36`, `F24`, `F25`).
`{CollisionShape, CollisionSpec, collisionSpec()}` became `{GeometryTypeInfo, GeometrySource, GeometrySpec,
buildShape(), geometrySize(), geometryPlacement()}`, keyed by the model's `vn::Type` descriptor; `addVisualBody()` /
`removeVisualBody()` and `add_visual` / `remove_visual` join the collision pair, and both add commands state one set whose
`shape` names the row and whose `size` / `input` are optional. The Visual and Collision pages share `GeometryEditForm`; a
mesh source is read on a worker before the document transaction; the collision table's pose reads `tf()` for every shape
kind; and `readRigidObject()` reuses the one mesh reader. Kit ABI `5u`; the collision-only vocabulary is gone.

Batch 32 is landed: an existing geometry is replaced at its row (`2.37`, `F26`). `setCollisionBody()` / `setVisualBody()`
write one shape and one placement into the entry a surface lists, so a body keeps its order; `setLinkCollision()` /
`setLinkVisual()` and `setObjectCollision()` / `setObjectVisual()` are the owner halves, and `RoboticsDocument::setCollision()`
/ `setVisual()` with `set_collision` / `set_visual` carry it to both document types without a command reading a type. The
link information panel's Collision and Visual pages gained a Replace button and fill their `GeometryEditForm` from the
selected row, so one form creates a geometry and rewrites one. The create and edit pairs now read their geometry
arguments through one `readGeometry()` - the parse, the worker hop and the failure sentences are stated once - and the
panel composes its argument list at run time through the additive `appfw::CommandArguments::fromValues(std::vector<...>)`
overload, so it states the one field the chosen row reads. The kit ABI stays `5u`: the batch adds functions, and an old
consumer never calls one it does not know.

Batch 33 is landed: a workcell is assembled from two kinds of object (`2.38`, `F27`). `kit::addDevice()` places a
device definition into a workcell through the same `addObject()` rule a rigid object uses, and `add_device` reads its
package on a worker and installs it through the structure edit, so the added device's frames join the state and every
surviving device keeps its pose; the added device is selected. The Edit tab gained an `Object` group (`Import device` /
`Import rigid object`) - importing acts inside the OPEN document, so it is a ribbon entry and not a Backstage page - and
the structure tree's menu gained `Import device…`. Two icons joined the palette. A device in a scene is an instance:
its links, joints and materials stay its definition's (`N18`).

Batch 34 is landed: the `Panels` group left the Edit tab (`2.39`, `F23`) and moved to a page of its own, so the editing
tab carries Document / Link / Object only. Its first form contributed the group to the shell's `vine.tab.render` page,
which batch 35 corrected: that page is the render pipeline and its shading switches, and the window's arrangement is a
different subject.

Batch 35 is landed: two pages, two subjects (`2.39`). The shell's `vine.tab.render` page is titled `Render` (渲染) - it
holds `Pipeline` and `Features`, nothing else - and the product's `robotstudio.tab.view` page (title `View`, role `View`)
carries the `Panels` group after the editing tab. No other tab holds the group. The render page keeps its id and role,
because products anchor to them; only its title changed.

Batch 36 is landed: the render page's id says what it is (`2.39`). `vine.tab.view` became `vine.tab.render`, and its
groups `view.pipeline` / `view.features` became `render.pipeline` / `render.features`, so the page, its title and its
anchor are one word. Its role stays `RibbonTabRole::View`: that is the conventional placement category, not the page's
name.

Batch 37 is landed as design only: a command earns a surface entry by its subject (`2.40`, `D21`). The registered
command list is the palette's subject; a surface states the entries its subject needs, so a command with a clickable
subject lives on that subject's surface and the ribbon carries only what has none or belongs to the document's
lifetime. Under the rule this product's editing page holds three entries, which retires "the page cannot hold them" as
an argument for another page. One deviation is named in `2.40` and opened as `RS21`: the ribbon's `Link` group still
carries the two link verbs the link list already offers.

Batch 38 is landed: the entry rule's first consequence (`2.40`, `F8`, `T39`). The ribbon's `Link` group is retired -
`add_link` / `remove_link` live on the link list's menu and in the link information panel, so the group was a second
path to each act and the editing page is Document + Object (reload, then the two imports). The group's two icons left
the resource with it, because a picture no button names is the same dead weight as the button. The case that pins
availability now asks the opposite direction: a SCENE command on a device document, where the button stays, disabled,
and the tooltip names the `device` type under the command's description (`T40`).

Batch 40 is landed: a refusal about which document is open takes its group off the page (`2.41`, `T40`, `T50`).
The framework gained a refusal policy the surface states - `Disable` (the default: grey with the reason), `Hide` (off the
surface) and `Ignore` (the surface owns its state) - and one rule of its own: only a refusal the current target cannot
outlive may be hidden, so the busy gate, a selection or a missing view keep greying because they can return
(`appfw-command-binding.md` 2.12, `appfw-ribbon.md` 2.10, `ADR-2026-12-08`). `Link` and `Object` state `Hide`, so a
device document shows Document + Link and a scene shows Document + Object, both re-derived on every switch; `Document`
keeps `Disable` and greys with its reason when nothing is open. `D17` is narrowed to its two surviving clauses - no
surface-level type table, no tab per document type - and the availability case that used to pin "greyed with the
type named" now pins both sides: a group that leaves and an entry that stays.

Batch 39 is landed: creation is put back where it belongs (`2.40`, `T49`). Batch 38 read "an entry only when the
command has no clickable subject" as a duty to remove the link verbs, but the link chain's only control was a right-click
on a row that must already exist - so creating a link had no visible door at all. `add_link` is back on the Edit tab
(the `Link` group, one entry) beside the other creates of an open document, while `remove_link` and the link's other
verbs stay on the row's menu and in the link information panel. The rule now states the condition it always meant: a
create verb never depends on a menu of the thing it must first create; the other creates state theirs in a visible form
(the materials list, the Collision and Visual pages).

Batch 41 is landed: the document's write half is one page (`2.32`, `F22`). A user reported that the Backstage had no
Save anywhere - `save_document` / `save_document_as` were palette-reachable only. They are the shell's commands, but
the promise is the product's: a document type declares its save format (MeshStudio's model declares none), so a page
built by the shell would offer a write a product cannot keep. The page uses the new `BackstagePageRole::Save`, which
orders it after Open without a position being stated. Two icons (`save.svg`, `save_as.svg`) joined the product's
resource, and `RobotStudioBackstageTest` pins the page's role, its two commands, its icons, its place after Open and
that a product hiding both commands gets no page.

Batch 42 is landed: the editing tab is titled `Edit` (`2.32`). `robotstudio.tab.robot` / `Robot` became
`robotstudio.tab.edit` / `Edit` (编辑): the tab edits a device definition OR a workcell, so "Robot" named the
application - the window's title already says which one this is - and MeshStudio's editing page has carried `Edit` for
the same subject. The product's View page anchors after the new id, and the ribbon comment states why the title names
the subject (`G6`, `G12`).

Batch 43 is landed: the View page groups its toggles by subject (`2.26`, `F23`, `T48`). One `Panels` band of six
buttons put a document tree, a link table and a teaching slider under one title. The panels do not split by DOCUMENT
TYPE - five of the six serve both types and `TeachingPanel` is the only scene-only one, which is why a type-based
table would be the surface table `D17` rejects - they split by what they SHOW: `Document` (Structure, Properties),
`Device` (Link List, Link Information, Materials) and `Scene` (Teaching). `PanelGroups` states that split where the
panels are named, and `installRobotStudioRibbon()` builds one `RibbonGroup` plus one `DockPanelToggles` per list,
skipping a list whose panels all failed to dock so no band stands empty (the `Panels` string left the catalogue).

Batch 44 is landed: a dirty close asks (`2.7`, `F28`, `C10`, `T51`). The family's own `canClose()` is gone - it
allowed a dirty document with no source to close silently, which stopped being true once every type declares a save
format (`saveExtensions()`), so a new robot could be lost without a word. The base rule refuses, and the product
installs the application's close question: `Save` / `Discard` / `Cancel` in the product's words, with a save-as for a
document that has no source and a sentence the framework presents when the write fails. The framework asks it only
after its busy gate and the document's own rule; the policy (`CloseQuestion::resolve`) is separate from the dialog, so
the GUI suite drives all three answers with no modal. The framework re-asks the gate after the question, because a
modal leaves the event loop live and a chain can start acting on the document while the user answers
(`appfw-close-and-quit.md` `2.14`, `P16`).

Batch 45 is landed: a quit asks too (`2.7`, `F29`, `C37`, `T52`). Closing the window silently discarded every dirty
document, because no product installed the window's close gate. `RobotStudioPlugin::installQuitQuestion()` now does,
and `askToQuit()` answers in the close's order - work acting on an open document first (naming the command), then the
same `CloseQuestion` once per document that cannot close silently, then the work again once a question ran - so a save
is never offered while a task may still change the document, and quitting never destroys a document a chain holds.
The walk REPEATS until a pass asks nothing new, because every question runs a modal: a document can close (its id
stops matching and it is skipped) or be created and left dirty while another one is being asked about, and a quit that
read the set once would discard it. Every close rule now answers the framework's one `CloseAnswer` - allowed /
refused-with-a-sentence / cancelled - so a cancelled quit presents nothing and a failed save's sentence travels
(`appfw-close-and-quit.md` F5, `2.15`, `4.3`, `T19`).

Batch 49 is landed: the picture states its frame rate (`F4`, `T53`). The readout already existed in the graphics
module (`FpsOverlay`, a HUD content object the recipe declares and the style shows), and MeshStudio had been declaring
it since its own first batch - RobotStudio had not, so its render area said nothing about the frame it was drawing. The
view now declares `stats_overlay` beside `gizmo_overlay` in ONE recipe write, because the two are the same kind of
fact (does the area HAVE the readout) and their visibility is the style's (`show_stats`), which a host may switch
without rebuilding the chain. Nothing in the framework changed: the two toggles are already the recipe/style split of
`appfw-render-view.md` 2.6, and each document's area measures its own frames, so two open windows report two numbers.

Batch 50 is landed: a coordinate is a kind of scene object (`2.42`, `F30`, `T54`).
`vn::robotics::workcell::Coordinate` derives from `SceneObject` and states `SceneObjectKind::Coordinate`; it carries no
body and no attributes, because a cell needs poses beside the bodies it holds (a pedestal, a tool position, a measuring
point) and an empty-bodied `RigidObject` would put "a part with no geometry yet" and "a frame" into one class.
`kit::addCoordinate()` refuses an empty name (the workcell would accept one, and the name is the whole identity), a taken
name and a foreign mount frame, and `add_coordinate` installs the object through the structure edit and selects it.
`WorkcellIO` writes `<obj type="coordinate">` and now switches on `kind()`, so the writer cannot name a kind with
another kind's body. The Edit tab's `Object` group and the tree's menu gained the entry, the tree prints the kind's own
word, and the properties panel counts coordinates in their own row. `SceneSummary` gained `coordinate_count`, which
moves the kit ABI to `6u`; two kit cases, the package round trip and the GUI case pin the whole path.

Batch 51 is landed: a teaching row reads as a dial rather than a line of a form (`F7`, `T55`). The two limits moved to a
line of their own over the ends of the groove they name, the `−` and `+` steps moved to either side of it, and the
caption became the row's ORDINAL inside its device (`DoF 1`, `DoF 2`, ...) instead of its joint's name - a sequence is
what a user teaches, and every device now starts at one. A workcell holding several devices separates each group's name
with a rule, so two devices' rows no longer read as one list; the IK solutions became a block of their own under the
pose rows (caption and rule, then the combo across the panel) instead of a caption beside a combo it squeezed, and the
mode and reference-frame pickers are closed by a rule of their own. Every row now states its value in one column width
- the widest value the rows on screen need - so a pose group's millimetres and its degrees line up instead of each
field taking the width of its own unit. `JointSlider` still owns the whole row shape and the panel still says only
which device a row belongs to (`C8`).

Batch 52 is landed: the scene's three creates present one dialog (`2.43`, `F31`, `T57`, `T58`). `Import device`,
`Import rigid object` and `Add coordinate` used to open the generated parameter form, where the mount was a free-text
field a user had to remember a name for; they now open `SceneCreateForm`, which reads the same declaration and asks
three rows in its order - the file (its picker filtered by the extensions the command accepts), the name (a field whose
placeholder is the declaration's own sentence about an empty value) and the mount (a combo: the world frame first,
then the open workcell's objects). An empty name and the world row send no token, so "empty keeps the package's name",
"empty asks for the file's stem" and "empty parent is the world frame" stay the commands' rules; the form's one own
check is a required field left blank. `add_device` gained an optional `name` so the dialog can state an instance's
identity - the name is written onto the device the read produced, before the workcell takes it, and the workcell's
uniqueness and mount refusals stay the kit's. The iteration round gave both product dialogs ONE chrome
(`ProductInputForm`): a short caption column (File / Name / Parent / Joint) instead of the declaration's sentence as a
label, the declaration's sentence as the field's placeholder, a problem line that hides while there is none (so the
dialog is as tall as its rows), and OK as the default button - `add_link`'s dialog reads the same way, and its
duplicated answer bookkeeping left with the chrome. Four GUI cases
cover the rows, the mount candidates, the omitted tokens and the cancel; the device-import case states a name and
finds it as the instance's identity.

Batch 53 is landed: a teaching row's drag poses the scene LIVE (`2.30`, `C29`, `F7`, `T59`). The row used to write only
on release, so the picture stood still while the hand moved - the feedback the surface exists for. It now states a
gesture twice: every move fires `on_preview`, and the release fires `on_commit` once. The two are one call with one
argument - `RoboticsDocument::applyJointValues(device, q, JointWrite::Preview | JointWrite::Commit)` - because the
DOCUMENT's format decides what each means: a scene's preview moves its state and fires `poseChanged`, so the view
re-poses the nodes it already built and nothing is written; its commit is the one content change (and it records even
when the previews already moved the state there, which `changed` alone cannot say - a `preview_pending_` flag carries
that). A device document answers `poseChanged` either way, because a pose is view state for its format. An end-effector
row deliberately does not preview: its value is a pose to SOLVE, and a solver per mouse move would let one drag jump
between branches. The panel also stops syncing the row the hand holds (`isDragging()`), so a refresh cannot pull the
handle back mid-drag, and a refused preview stays quiet because the release states the same write. The rejected option
`D12` keeps its rejection - CONTENT per tick is still wrong - and the preview is the adopted answer.

Batch 54 is landed: the product stopped owning a form (`2.43`, `F31`, `T57`, `T58`). `ProductInputForm` was a chrome
plus two subclasses that each walked the declaration for themselves - a `RowKind` switch on the parameter's NAME, its
own `--name value` spelling and its own three sentences for a blank field - and the framework's
`gui::CommandParameterDialog` was already that dialog. The product form is now one override of one hook: `objectNames()`
answers the open document's names, and the declaration supplies every other row. For that, the framework's
`CommandParameter` gained `label` (a word for the caption, while `description` stays the sentence that becomes the
placeholder or the drop-down's tooltip) and `names_object` (a text value that names one of the open document's own
objects - a prompt fact, not a new `CommandParameterKind`, because the value, its conversion and its validation are a
`String`'s; `D14`). Every declaration that names such an object states it, so a later form needs no per-command code.
One visible consequence is deliberate: a parent drop-down's first row is the framework's `(Not set)` rather than the
product's own word for the command's rule, so the form invents no rule and every drop-down reads the same way; the
declaration's sentence rides on the drop-down's tooltip.

Batch 55 is landed: the teaching panel's fixed shell is a `.ui` file, and the rows stay code (`F7`, `2.34`).
`TeachingPanel.ui` now describes what every scene shows the same way - the mode and reference pickers on one grid (the
caption column sizes itself from the widest caption, so the `fontMetrics().horizontalAdvance(...)` width hack is
gone), the rule that closes them, the sentence and the two home verbs - while a row is still built in code because it
exists only when a device states a degree of freedom. The words stay in the class: `lupdate` extracts a `.ui` literal
under the form's own context. The same pass removed two second spellings the panel had accumulated: a device's state is
read through `RoboticsDocument::state()` everywhere instead of also through `SceneSource::state` (which is always the
same object, so the pointer's null checks were unreachable), and the panel's own caption is the builder's, not a
mirror kept beside the widget.

Batch 56 is landed: a panel's default side states its job (`2.26`). The two lists dock on the LEFT - the scene object
tree (the structure of a workcell) and the link list (the chain a device definition grows) - and every fact or edit
surface docks on the RIGHT: Properties (the document and the selection), Link Information (one link's facts and
fields), Materials (the library the builder edits) and Teaching (the scene's joints and pose). `installPanel()` gained
the area as its last argument, and each call passes it beside the id and the title it already names the panel by, so
no second side table exists. `DockAreas` keeps its framework meaning; the product only chooses which side a list and
a fact read from, and a user may drag either afterwards.

Batch 57 is landed: a cell's objects have a mover (`2.44`, `F32`, `T60`). A scene could add, rename, mount and remove
its objects but never state WHERE one sits, because a mount names a parent and nothing else moved the object under it.
`kit::ObjectPose` states six numbers plus the reference frame they are read in; `kit::objectPose()` decomposes the
object's base frame in that frame through the scene state and `kit::setObjectPose()` composes the stated pose into the
object's parent frame once, refusing an unknown object and a reference frame of another workcell and answering
`changed == false` for the pose the object already holds. `SceneObjectPosePanel` (`robotstudio.dock.pose`, title Pose)
shows the selected object's name, the scene's reference frames, the six shared `PlacementEdit` fields and Ok / Reset;
a finished field writes the document verb `RoboticsDocument::setObjectPose()` (the scene commits one content change,
a device definition answers its sentence), a reference pick only restates the numbers, and Ok / Reset keep ONE
baseline captured when the subject changes so a content refresh cannot turn Reset into a no-op (`P16`, `P17`). The
reference-frame list - the world frame then every object's base frame - was extracted to `ReferenceFrames.hpp`, so the
teaching panel's end-effector picker and this one cannot drift. Kit + GUI tests pin the path: a pose stated in a
table's frame reaches the world through it, a no-op changes nothing, and a device document states why it has none.

Batch 58 iterated on batch 57's seams without changing what it does (`2.44`, `T60`). The pose convention moved out of
`GeometryBuild.hpp` into `PoseConvention.hpp`: a scene placement reads no geometry table, so the dependency now names
the fact it uses, and `poseTransform()` gained the `GeometryPlacement` overload the four geometry call sites share. The
scene-object lookup is one function, so a placement and a body edit answer an unknown name with the same sentence. The
consistency of the value and its consumers followed: `SceneSource` moved beside its own name (`SceneSource.hpp`) so a
panel that lists a scene's frames no longer includes the document family for a value, and the reference-frame combo
became `ReferenceFramePicker`, the one owner of the list, the refill and "which frame is shown" - the teaching panel
lost its own copy of all three. `SceneObjectPosePanel::show()` became `refreshSubject()` (a private `show()` hid the
widget's own), Ok now commits the fields before it records the baseline, and a kit case pins the claim that a pose read
in a frame that moves follows the scene's state.

Batch 59 gave a device definition its information page (`2.45`, `F33`, `T61`, `T62`). The reference builder's device
information panel had no counterpart: the model already carried `DeviceMetadata` (id, name, description, serial
number, manufacturer, model, author, version, timestamps, length unit, recorded IK solver) and
`DeviceData::additional_parameters`, and `DeviceIO` round-tripped both, but nothing could edit them. `kit::setMetadata()`
and `kit::setAdditionalParameters()` are the two definition-wide edits over the same `Draft`, the document family gained
the two whole-value verbs, and `DeviceMetadataPanel` (`robotstudio.dock.metadata`, title Device Information) is the
surface: a `Metadata` page (eight editable fields, the solver combo for a motion device, the facts) and a `Parameters`
page (key/value rows with Add / Remove). The properties panel stopped repeating identity/serial/manufacturer/version/model
- their home is the definition page - and the device's own facts stay where they were. Encoding the solver choice
surfaced a defect at its cause: `DeviceIO` applied the recorded solver after `init()`, so an installed definition (any
kit edit) silently reset a Pieper device to the iterative solver; `MotionDevice::init()` now applies the recorded
preference itself (falling back when the chain cannot use it), and the loader only states the fallback warning. Two
smaller parity gaps closed with it: `kit::geometryTypes()` gained `cone` and `ellipsoid` rows (the model classes and the
IO tags already existed), and the material panel's `Pick colour…` fills its RGBA fields from the system picker without
writing, so Apply stays the one command.

Batch 60 made the scanner a buildable kind with a surface of its own (`2.46`, `F34`, `T63`). The catalogue gained its
fourth row - a `Scanner` over a `ScannerData` with one base link - and `kit/ScannerEdit.hpp` states what a scanner link
IS and sees with: the optical role (`linkRole` / `setLinkRole`), the pinhole numbers (`pinholeSpec` / `setPinhole`) and
the measurement volume (`measurementParameters` / `setMeasurementParameters`). The role is DERIVED, not stored: a camera
or a projector names its frame, a link's base frame IS the carrier joint's frame, and the base link takes none - the
reference builder's rule, and the reason the link list's `Kind` cell states it without a model field. The link
information panel gained an `Optics` page (the role plus eight pinhole numbers), and the device information panel was
renamed `DeviceInfoPanel` (`robotstudio.dock.info`) because it now holds a third fact: the `Measurement` page with the
origin frame and the three view planes. `Draft` moved into `kit/src/DefinitionDraft.hpp`, so the device-structure and
scanner verbs share one clone.

### 9.2 Known Gaps and Backlog

| Item | What | Trigger |
|---|---|---|
| `RS1` | The rest of device-definition editing: edit an EXISTING geometry's shape or placement beyond the live fields (creating, removing and rewriting one has landed, `F24`-`F26`), and a multi-DoF joint's per-degree-of-freedom state, each through the same new-definition install path (`2.16`, `2.18`, `2.21`, `2.33`). The device metadata (id, name, product facts, version, solver preference, misc parameters) landed in batch 59 (`2.45`, `F33`) | a user needs to repair or reshape a robot beyond rename/remove/append/re-parent a link, edit one joint's single DoF, manage materials, assign a visual's material, create/remove/replace a body's geometries, or edit the definition's identity and misc parameters |
| `RS2` | Multi-selection and a transform gizmo (move/rotate a rigid object or a frame) | a user asks to place an object by dragging it |
| `RS3` | Undo for both documents (snapshot shape and cost to be measured) | a user asks to undo an edit after a save-less session |
| `RS4` | IK-by-dragging a TCP, with solver choice | a user asks to pose the robot by its tool |
| `RS5` | Collision query and display | `vn::robotics::proximity` gains an FCL (or other) backend |
| `RS6` | A rigid-object role in the model (part / fixture / attachment), if the model gains it | a consumer needs the classification in the package |
| `RS7` | Incremental scene updates instead of a full rebuild | a measured rebuild cost on a large workcell becomes visible |
| `RS8` | A batch/script front end over the same commands | a scripting or automation consumer exists |
| `RS11` | Branched device definitions | A second end / multi-chain kinematics: `MotionDevice` builds one `SerialKinematics` from the base to the first end, and a teaching row now reads its own joint's bounds, but a definition with two ends still has no kinematics that poses it; decide multi-chain support or a builder refusal (`add_link` accepts any parent link today) (`2.31`) | a definition needs two ends - a dual-arm cell, a gantry with two carried axes |
| `RS13` | A pose preview for a standalone device | The `poseChanged` arm exists (`2.11`) and no surface writes it: a preview control on the device document - the Joint page's value becoming a stateable field is the smallest consumer - would let a definition be posed while it is built | a user asks to move a joint while building a definition |
| `RS14` | A units picker (radians, metres) | The rejected `D10`: a product or per-panel choice that changes `jointUnits()` and nothing else, because no surface states a scale of its own (`2.29`) | a user works in radians or metres and asks for it |
| `RS15` | A device picker or filter in the teaching dock | The rejected `D13`: a combo that focuses one device of the scene; the rows scroll today, so the dock stays usable until a workcell's device count makes the list hard to read (`3.8`) | a user asks to focus one device among many |
| `RS18` | A scene object's geometries in a panel | The verbs are landed (`2.33`): `add_collision` / `remove_collision` / `add_visual` / `remove_visual` edit a rigid object of a scene through the family. What is missing is the surface - a Geometry section on the object panel that lists a rigid object's geometries (shape, size, offset, rotation), creates one and removes a row, read-only like the link panel's for a document that is not the definition | a user asks to approximate a part for collision checking without a script, or `RS5` lands and a geometry has to be authored before it can be checked |
| `RS19` | BREP and point-cloud geometry sources | The table offers `box` / `cylinder` / `sphere` / `cone` / `ellipsoid` / `mesh`; a BREP or point cloud is a model class without a create row because the workcell IO reads primitives and triangle meshes only. Add the row and the reader branch when a loader can create one from a file; the form, the commands and `GeometrySource` do not change (`2.36`) | the workcell IO (or a kit-callable loader) can create a `BrepShape` / `PointCloud` from a file, or a package carries one that must be authored |
| `RS23` | Identity maintenance at save | The reference builder generates a missing UUID before a save, refreshes `modified_time` and bumps an integer revision on a content change. Vine stores free strings (`id`, `version`, `create_time`, `modified_time`) that the page edits, and its export unit is an IO option rather than a stored fact, so a product-side writer would invent a rule the format does not have (`N24`, `C40`). The work is a save hook with a stated identity rule, if an exchange consumer ever asks for one | an exchange tool treats `id` + `version` as the definition's identity, or a user asks why a save does not update the timestamps |

### 9.3 Compatibility and Migration

- The product is new: no existing document, plugin id or command name is renamed.
- `robotstudio` is already the reserved product id and plugin domain (`AppConfig.hpp` names it); this design takes it, not a new spelling.
- `ROBOTSTUDIO_KIT_ABI_VERSION` is `2u` from batch 5: `DefinitionEdit` gained its `changed` field and `JointSpec` joined the published surface. It moves on signature, struct-layout or enum-width changes; adding a function alone does not move it. Batch 6 adds `readRigidObject` and its result struct without changing an existing layout, so the version stays `2u`; batch 7 adds `MaterialSpec` and four functions, no existing layout, so it stays `2u`; batch 8 adds `assignVisualMaterial`, a function only, so it stays `2u`; batch 9 adds `setLinkParent`, a function only, so it stays `2u`.
- Batch 10 adds the teaching panel, which is plugin-private, so the kit is untouched and the version stays `2u`.
- Batch 11 moves it to `3u`: `createDevice(name)` is replaced by the kind catalogue (`DeviceKindInfo`, `deviceKinds()`, `findDeviceKind()`, `kBaseLinkName`). The migration is one call site (the product's factory, now reading the catalogue) and the catalogue is additive, but a removed function and a new public struct are what the number states.
- Batch 13 adds `ChainLink`, `deviceChain()` and `carrierJoint()`: a new struct and two functions, no change to an existing layout or signature, so the version stays `3u`.
- Batch 18 renames only plugin-private names (no SDK type, no ABI, no command name): `RobotDocument` ->
  `RoboticsDocument`, `SceneDocument` -> `WorkcellDocument`, `RobotRenderView` -> `SceneRenderView`,
  `RobotSceneBuild` -> `SceneBuild`, `buildRobotScene` -> `sceneFromSource`, `reposeRobotScene` -> `reposeScene`,
  `RobotDocumentTypes.*` -> `RoboticsDocumentTypes.*`, `RobotOpeners.hpp` -> `DocumentOpeners.hpp`, <!-- drift-ok -->
  `RobotPayloads.*` -> `DocumentPayloads.*`, `PropertiesPanel` -> `SceneObjectInfoPanel` (the dock keeps the id and
  title "Properties"; the class names the model type it reports on, so "object" does not collide with `vn::Object`),
  `robotText` -> `productText`, and `ReloadDocumentCommand` ->
  `ReloadRoboticsDocumentCommand` (the
  class only; the registered command stays `reload_document`). "Scene" is now used only for what the view consumes
  (`SceneSource`, `SceneBuild`, `SceneRenderView`), while `WorkcellDocument` names the document whose content is one
  workcell, so the word no longer names two things.
- Batch 19 splits plugin-private widgets and helpers into their own headers (`FactRow.hpp`, `ProductText.hpp`, and
  the link panel's form headers - one per subject since batch 26: `LinkIdentityForm.hpp`, `JointEditForm.hpp`, <!-- drift-ok -->
  `GeometryEditForm.hpp`, all three since replaced by the panel's four pages, `2.34`); no SDK type, command name or <!-- drift-ok -->
  dock id changes, so the kit ABI stays `3u`.
- Batch 20 changes no SDK layout, signature or enum width: `setJoint` now stores an inverted limit pair ordered (the
  struct has always carried two `double`s), and `JointUnits.hpp` / `JointSlider.hpp` / `WheelGuard.hpp` are
  plugin-private. The kit ABI stays `3u`. A caller that relied on `setJoint` storing `[10, -10]` verbatim would now read
  `[-10, 10]`; the model already treated the first as "unbounded", so no working definition changes meaning.
- Batch 26 adds the collision vocabulary to the kit (`CollisionShape`, `CollisionSpec`, `collisionSpec`,
  `addCollisionBody`, `removeCollisionBody`, and the two owner wrappers) and two command names (`add_collision`,
  `remove_collision`) declared for both document types: additive, so the kit ABI stays `3u`. The panel's form class
  split into `LinkIdentityForm` / `JointEditForm` / `CollisionEditForm`, which are plugin-private headers. A script that
  ran `add_collision` before this batch does not exist - the command is new in this batch - so no call site migrates;
  a caller that had reached `kit::addLinkCollision` directly is unaffected (the function kept its signature).
- Batch 27 moves the kit to `4u`: `addCollisionBody` / `removeCollisionBody` take an `IRigidBody&` instead of a
  `RigidBody&`, the `RigidBody` value type is replaced by `IRigidBody`, and the owners' `body()` accessor is gone. A caller
  migrates by passing the owner itself (`addCollisionBody(*link, spec)`) and by reading `owner.visuals()` /
  `owner.collisions()` instead of `owner.body().…`; `Link` and `RigidObject` also gain the interface base, so a consumer
  of `vn::RoboticsCore` recompiles with this batch.
- Batch 28 renames the product's file doors: a device opens and saves only as `.rsdev`, a scene only as `.rspkg`; a
  `.vdevpkg` / `.vwspkg` path is no longer accepted, and the loose `.vdev` / `.vcell` forms are not product doors. The
  IO module keeps its loose-workcell seam (`WorkcellIO::loadXml` / `DeviceIO::parseDeviceXml`), but `DeviceIO::loadXml`
  is removed, so `DeviceIO::loadPkg` is the only device entry point. The containers did not change, so an existing
  `.vdevpkg` / `.vwspkg` file migrates by renaming it to the new extension; no kit signature or layout changed, so the
  kit ABI stays `4u`.
- Batch 29 reorganises the plugin's own sources only (2.35): the six layer directories, and one `.cpp` per class. No SDK
  type, command name, dock id, translation context or included path changed, so a consumer of `robotstudio::Kit` or of
  the plugin's commands is unaffected; the kit ABI stays `4u`. A contributor migrates by editing the file under its
  layer (`panels/`, `forms/`, `documents/`, `scene/`, `ribbon/`, `commands/`), which the plugin and the GUI suite reach
  through the same bare header names as before.
- Batch 32 adds kit functions (`setCollisionBody`, `setVisualBody`, `setLinkCollision`, `setLinkVisual`,
  `setObjectCollision`, `setObjectVisual`) and two document verbs, and the kit's own rule does not bump the ABI for a
  function an old consumer never calls, so it stays `5u`; no existing signature, layout or command parameter changed, so
  a consumer of `robotstudio::Kit` recompiles without a source change. `appfw::CommandArguments::fromValues(std::vector<...>)`
  is an additive overload: a call written with a braced list still selects the initializer-list form and produces the
  same canonical record.
- Batch 33 adds `kit::addDevice()` (a function) and the `add_device` command, plus one ribbon group and one tree entry:
  the kit ABI stays `5u`, no existing command signature changed, and a device already in a saved workcell round-trips
  exactly as before - the batch adds a way to put one there.
- Batch 34 moves the product's `Panels` group from its own tab to a page of its own (2.39): a surface placement only -
  no command, dock id, group id, icon, translation context or kit signature changed. Batch 35 gives that page its own
  name by titling the shell's page `Render`, so one name states one subject; the render page keeps its id and role
  (`vine.tab.render`, `RibbonTabRole::View`) because products anchor to them, and a host that hides every display group
  still gets the product's page, which then is the window's only View page.
- Batch 36 renames the render page's id and group ids (`vine.tab.view` -> `vine.tab.render`, `view.pipeline` /
  `view.features` -> `render.pipeline` / `render.features`) so the page's identity states what it is; the role stays
  `RibbonTabRole::View` (the placement category). A product that anchors `after("vine.tab.view")` must use
  `vine.tab.render`: an unknown anchor places the tab at the end of the non-terminal block, without an error - so the
  one thing to check after migrating is where the tab landed.
- Batch 50 adds a scene object kind and one kit function: `Coordinate` (a new class in `vn::robotics::core`, additive),
  `kit::addCoordinate()` and the `add_coordinate` command, plus one `SceneSummary` field. `ROBOTSTUDIO_KIT_ABI_VERSION`
  moves to `6u` because `SceneSummary` is returned by value - a consumer compiled against `5u` must be rebuilt, which
  is the rule the kit's global header states for a struct's layout. A workcell package that holds no coordinate loads
  and writes exactly as before; an older reader refuses `type="coordinate"` with its unknown-type sentence instead of
  dropping the object, which is the one direction the new kind could not be made invisible in.
- Batch 52 adds one declared parameter and one plugin-private form: `add_device` declares an optional `name` (a script
  that does not pass it keeps the package's name, so nothing it wrote changes meaning), and a form presents
  the scene's three creates. No kit signature, layout or enum width changed, so `ROBOTSTUDIO_KIT_ABI_VERSION` stays
  `6u`; the forms are plugin-private and their registration is undone in `unload()`.
- Batch 54 replaces that form with the framework's default one: `ProductInputForm` now derives from
  `gui::CommandParameterDialog` and overrides one hook, and the framework's `CommandParameter` gained two optional
  fields (`label`, `names_object`). A command's tokens, its statuses and every kit signature are unchanged - the field
  a user sees is the same value under the same `--name` - so nothing outside the plugin recompiles for a reason other
  than the framework's own headers (`appfw-command-arguments.md` 9.3).
- Batch 53 changes one plugin-private virtual only: `RoboticsDocument::applyJointValues()` gained a `JointWrite`
  argument, so the documents recompile and nothing outside the plugin does - the kit, its ABI (`6u`) and every command
  are untouched. A caller inside the plugin states `Preview` for the pose a drag is still moving or `Commit` for the
  gesture's end (`2.30`).
- `JointSpec` gained `velocity_limit` / `acceleration_limit`, the per-degree-of-freedom dynamic limits the model's
  `DofInfo` already carried but the edit could not state; `ROBOTSTUDIO_KIT_ABI_VERSION` moves to `7u`, because the
  struct is passed by value and a consumer compiled against `6u` must be rebuilt. `set_joint` gained the optional
  `velocity` / `acceleration` parameters - a script that omits them keeps each joint's current limits - so no existing
  command call or saved package changes meaning.
- The link information panel's geometry pages are LIVE editors (`2.37`): the fields edit the row the table selected and
  every commit rewrites it through `RoboticsDocument::setVisual` / `setCollision`, Add appends the default geometry, and
  the Replace and Apply-material buttons are gone. A mesh source still travels as `set_visual` / `set_collision`, because
  its read belongs on a worker (`2.17`). A stored shape's placement is now editable without its file, so `N17` narrows to
  "a new mesh states its file"; `RS19`'s conversion is one explicit pick. No SDK signature, layout or enum width
  changes: the kit ABI stays `7u`.
- The link information panel is four pages and one `.ui` file (`2.34`): `Basic` / `Joint` / `Visual` / `Collision`,
  nothing above them, the name field as the `rename_link` request, the parent as a fact, and the six-number
  `PlacementEdit` as the one widget the pages share. The three plugin-private editor forms (`LinkIdentityForm`,
  `JointEditForm`, `GeometryEditForm`) are deleted with the panel's `reparentTo` / `parentChoice` / `parentEditable`
  seams; the `set_link_parent` command and its kit function are unchanged, and the GUI suite now covers the command
  instead of the panel's parent row. No SDK signature, layout or enum width changes: the kit ABI stays `7u`.
- The workcell package is `.rscell`, not `.rspkg` (`2.7`): the suffixes now name what each file stores (`rsdev` a
  device, `rscell` a workcell) instead of mixing a subject and a container. The zip container and every kit signature
  are unchanged, so an existing `.rspkg` file migrates by renaming it; a `.rspkg` path is no longer accepted and
  `ROBOTSTUDIO_KIT_ABI_VERSION` stays `7u`.
- Batch 57 adds a scene object's placement to the kit (`ObjectPose`, `objectPose()`, `setObjectPose()`) and
  plugin-private surfaces (`SceneObjectPosePanel`, `ReferenceFrames`). A new struct and two functions change no
  existing layout, signature or enum width, so `ROBOTSTUDIO_KIT_ABI_VERSION` stays `7u`; a saved workcell round-trips
  unchanged because the edit writes the same `<origin>` the IO already stores. The teaching panel's reference list is
  now built by the shared helper, and its visible list is unchanged.
- Batch 59 adds `kit::setMetadata()` and `kit::setAdditionalParameters()` (two functions) and two geometry rows
  (`cone`, `ellipsoid`). No existing signature, struct layout or enum width changes, so `ROBOTSTUDIO_KIT_ABI_VERSION`
  stays `7u`; a device package written before this batch loads unchanged. The one behaviour change is in the robotics
  core: `MotionDevice::init()` now applies the recorded `DeviceMetadata::ik_solver_type` (falling back to the iterative
  solver when the chain cannot use the analytic one), which is the rule `DeviceIO` applied after `init()` until now -
  so an edit's installed definition answers the solver the file states instead of resetting it. The device information
  page is plugin-private, and the properties panel no longer lists identity/serial/manufacturer/version/model (they
  live on the definition page, `2.45`).

- Batch 60 adds one catalogue row and one public header: `kit::deviceKinds()` gains `scanner` (whose factory builds a
  `Scanner`), and `kit/ScannerEdit.hpp` adds `LinkRole`, `PinholeSpec`, `isScanner`, `linkRole`, `setLinkRole`,
  `pinholeSpec`, `setPinhole`, `measurementParameters` and `setMeasurementParameters` - additive, with no existing
  layout, signature or enum width changed, so `ROBOTSTUDIO_KIT_ABI_VERSION` stays `7u`. A device package that holds a
  scanner loads, edits and saves exactly as before; what is new is that one can be BUILT. The device information
  dock moved from `robotstudio.dock.metadata` to `robotstudio.dock.info` and its class from `DeviceMetadataPanel` to
  `DeviceInfoPanel`; both are plugin-private, so no command, type id, translation context or kit signature migrates.

- Batch 61 states one rule instead of three. The one behaviour change: a role switch between a camera and a projector
  KEEPS the numbers the frame already stated (both are pinhole parts, and with no undo `RS1` a dropped spec would be
  unrecoverable), while clearing drops them with the part (`2.46`, `C41`, `R35`, `T63`). Nothing public moved - no
  struct layout, signature or enum width changed - so `ROBOTSTUDIO_KIT_ABI_VERSION` stays `7u`, and a package saved
  before this batch loads unchanged. The rest is structure behind the same answers: `addLink()` and the scanner verbs
  open one `Draft` (`DefinitionDraft.hpp`), one private query (`opticalPart`) answers which part names a frame and
  what role that gives the link, the three view planes and the two part containers are each walked once, and the kind
  catalogue builds every kind through one factory shape. The Optics page derives what it OFFERS on every refresh and
  protects only the VALUES a user is typing (`G11`, `P16`), and its eight numbers have one enum-to-widget mapping.

- Batch 62 applies the contract-first rule to the scanner's own verbs (`G4`): the second `dynamic_cast` and its "not a
  scanner" refusal in `setLinkRole()`, `setPinhole()` and `setMeasurementParameters()` could never run - the draft is a
  clone of the definition `isScanner()` just accepted - so they are gone, and `scannerData()` / `scannerDataOf()` state
  the one cast and the one downcast. The four refusals both part verbs share (not a scanner, unknown link, base link,
  unnamed carrier joint) are answered by one `opticalTarget()`. `kit::linkOptics()` adds the combined read `LinkOptics`
  (role plus numbers) and the two single-fact reads become its projections, so the Optics page resolves the link, its
  carrier and its part once per refresh instead of three times - that refresh also runs while a joint is dragged
  (`G10`). Additive symbols only: no existing layout, signature or enum width changes, so `ROBOTSTUDIO_KIT_ABI_VERSION`
  stays `7u`. One user-visible change: the base link and an unnamed carrier joint now answer one sentence shared by
  both part verbs instead of two verb-specific ones.

## 10. References

### 10.1 Code

- `src/robotics/core/sdk/vine/robotics/workcell/Workcell.hpp`, `Device.hpp`, `MotionDevice.hpp`, `RigidObject.hpp`, `Coordinate.hpp`, `SceneObject.hpp`, `Visual.hpp`, `IRigidBody.hpp` — the model the documents own.
- `src/robotics/core/sdk/vine/robotics/kinematics/Frame.hpp`, `State.hpp`, `Q.hpp`, `SerialKinematics.hpp`, `KinematicsBase.hpp` — poses, state and IK.
- `src/robotics/io/sdk/vine/robotics/io/DeviceIO.hpp`, `WorkcellIO.hpp` — the two file formats and their VFS packaging.
- `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `SceneBuild.hpp`, `Scene.hpp`, `Group.hpp`, `StateNode.hpp` — what the view builds.
- `src/apps/robotstudio/kit/sdk/robotstudio/kit/DeviceKinds.hpp` — `DeviceKindInfo`, `deviceKinds()`, `findDeviceKind()`, `kBaseLinkName`: the closed kind table a new device states its kind from (2.23).
- `src/apps/robotstudio/kit/sdk/robotstudio/kit/ScannerEdit.hpp` - `LinkRole`, `PinholeSpec`, `LinkOptics`, `isScanner()`, `linkRole()`, `linkOptics()`, `setLinkRole()`, `pinholeSpec()`, `setPinhole()`, `measurementParameters()`, `setMeasurementParameters()`: what a scanner link is optically, and the volume it measures (2.46).
- `src/apps/robotstudio/kit/sdk/robotstudio/kit/DeviceEdit.hpp` — `LinkSpec`, `addLink`, `DefinitionEdit`: the builder's one edit (2.16).
- `src/apps/robotstudio/kit/sdk/robotstudio/kit/Chain.hpp` — `ChainLink`, `deviceChain()`, `carrierJoint()`: the chain as the builder's surfaces show it, walked once (2.25).
- `src/apps/robotstudio/plugins/robotstudio/src/documents/` (`RoboticsDocument`, `DeviceDocument`, `WorkcellDocument`,
  `RoboticsDocumentTypes`, `DocumentPayloads`, `DocumentOpeners`, `CloseQuestion`), `scene/` (`SceneBuild`, `SceneRenderView`),
  `panels/` (`PanelBase`, `FactRow`, `ProductText`, `JointUnits`, `PanelIcons`, `JointSlider`, `WheelGuard`,
  `PlacementEdit`, `ReferenceFrames`, `SceneObjectTreePanel`, `SceneObjectInfoPanel`, `SceneObjectPosePanel`,
  `TeachingPanel`, `LinkListPanel`, `LinkInfoPanel`, `MaterialListPanel`, `DeviceInfoPanel`, `LinkInfoOpticsPage`), `forms/` (`ProductInputForm`), `ribbon/`
  (`RobotStudioRibbon`, `RobotStudioBackstage`) - the one product input form (the framework's declaration form plus the
  open document's names), the eight docks, their one subscription and selection rule, the one fact row they are built
  from, the one six-number placement input the joint pose and both geometry pages state, the one unit vocabulary a
  joint value is stated in, the one picture each panel offers its toggle and the one wheel rule their numeric controls
  share; every class declares in a header and defines in its same-named `.cpp` (2.35), and the layers are private
  include roots of the plugin and of the GUI suite (2.10, 2.17, 2.26, 2.28, 2.29, 2.30, 2.34, 2.45).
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

- The reference tool at `/home/sa/vmr` (not part of this repository): its device builder, scene builder, scene core and builder base are the business reference only; none of its code, types or file formats are adopted. Its device-builder panels (`VLinkListPanel` / `VLinkInfoPanel`, "Link List" / "Link Information") are the vocabulary the two builder panels follow (2.17).
