# ADR-2026-12-06: RobotStudio is one front end with two document types

- Status: accepted (design only; no code landed yet)
- Date: 2026-12-06
- Related: `../design/robotstudio.md`, `../backlog/robotstudio.md`

## Background

The reference robot tool ships two separate applications — a device builder and a scene builder — over a shared
scene core. Vine already owns the business those applications wrap: `vn::robotics::workcell` (a `Workcell` that
uniquely owns every scene object, a `Device` built from immutable `DeviceData`, a `MotionDevice` with joint state,
home and IK, a `RigidObject` with visuals and collisions) and `vn::robotics::io` (a device package `.vdevpkg` and a
workcell package `.vwspkg`, both over a VFS). What Vine does not have is the product: `src/apps/robotstudio/` is an
empty product root.

Two questions had to be answered before any code:

1. One executable or two? The product template (`apps-product-template.md`) shows a product with a GUI and a console
   front end, and MeshStudio is its reference implementation.
2. One document type or two? A device definition and a workcell are different subjects with different file formats,
   different ownership (a definition is immutable once handed to a `Device`; a workcell owns its instances) and
   different save rules.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Two executables, one per builder (the reference shape) | Each process states one job; a device builder can ship without a scene builder | Two boots, two plugin loads, two copies of the view/panel logic over one shared model; the user asked for one executable (`G1`, `G5`, `G7`) |
| B. One executable, two document types (**adopted**) | One boot, one plugin load, one view; the tab strip, `DocumentManager`, view registry and command requirements already speak "document type"; the two formats stay separate | The template's "two thin front ends" checklist item is deviated from; the deviation is stated and gated on a consumer (`G8`) |
| C. One executable, one document type with a `device`/`scene` mode flag | One type id | A mode hides two lifetimes and two formats; every command, view and panel branches on a flag instead of reading the registered type (`G1`, `G4`) |
| D. One executable, one scene document that embeds device documents | One type | A device package is not a workcell package; wrapping one in the other invents a world frame and an object tree the file does not contain (`G13`) |
| E. Business inside the content plugin | No library to publish | A plugin is a `MODULE` no image can link; no headless suite reaches the rules (`G2`, `G10`) |

## Decision

Adopt **B**:

- One product root, one GUI executable (`RobotStudio`), one content plugin (`vn_plugin_robotstudio`) and one product
  library (`robotstudio::Kit`, the published package `RobotStudio`). No console front end in this round; its absence
  is recorded as a trigger-gated backlog item (`RS8` in `../backlog/robotstudio.md`), not as an omission.
- Two document types, registered by the plugin under the ids `device` and `scene`. Each owns its subject
  (`Device` + `State`, `Workcell` + `State`), records the file source its opener read, announces its own content
  change, saves through the format that source names, and answers `canClose()` for a dirty document with a source.
- One view (`RobotRenderView`) registered for both ids, reading a plugin-private `SceneSource` (root frame, borrowed
  object list, `const kinematics::State&`). The robotics-to-graphics walk (`RobotSceneBuild`) lives in the plugin,
  because `vn::Graphics` must not depend on `vn::RoboticsCore` and `vn::RoboticsCore` must not depend on
  `vn::Graphics` (`G2`, `G13`).
- The kit is the business: read/save rules with a reason, scene-edit compositions over `Workcell`, and summaries for
  the panels. It links `vn::RoboticsCore` / `vn::RoboticsIO` / `vn::Models` / `vn::MeshIO` / `vn::Progress` and no
  `vn::Appfw` or `vn::Graphics`; the document types stay plugin-private headers.
- A device's joint pose is view state (the device package does not store it); a scene's joint values are document
  content (the workcell package does). One rule (design 2.7) decides both, so no panel or command invents its own.

## Consequences

- **Good**: one boot and one view; the two formats keep their own rules; the product is the second consumer of the
  product template, which is what the template says proves it composes. The kit is testable with no window, and its
  link line is the proof that the document type stayed out of it.
- **Bad / cost**: the template's conformance checklist has one deliberate deviation (front ends), which the product
  design page records instead of hiding; a future scripting consumer needs its own front-end decision rather than a
  flag; and the shared view introduces one plugin-private `SceneSource` shape that a third document type must answer.
- **Trigger (when to reopen)**: a batch/automation consumer appears (add a console front end over the same commands,
  `RS8`); or a second product wants the workcell-to-scene walk (promote it to a framework capability only when that
  consumer exists, `G8`); or a user needs to build a device definition inside this product (then `RS1`'s draft/builder
  lands and the device document gains its first real edits).

## Amendment (2026-12-07)

The decision is unchanged; the private names it states were later unified (design `2.27`, `9.3`). The family base
`RobotDocument` became `RoboticsDocument` (the old name read as "one robot arm document"), the workcell document
`SceneDocument` became `WorkcellDocument` (its content IS a workcell), `RobotRenderView` became `SceneRenderView`,
`RobotSceneBuild` became `SceneBuild` (`buildRobotScene` -> `sceneFromSource`, `reposeRobotScene` -> `reposeScene`),
and `RobotDocumentTypes` / `RobotOpeners` / `RobotPayloads` became `RoboticsDocumentTypes` / `DocumentOpeners` /
`DocumentPayloads`. The structure, ownership and reasoning of this record are unaffected.

## Amendment (2026-12-08)

The decision is unchanged; the package names it states were later rebranded. The device package is `.rsdev` and the
workcell package `.rspkg` (`../design/robotics-io-design.md` 1.2 / F4); the loose `.vdev` / `.vcell` XML loaders remain
a module seam, not product doors. The structure, ownership and reasoning of this record are unaffected.

## Amendment (2026-12-10)

The decision is unchanged; the workcell package was renamed after the object it stores. The device package stays
`.rsdev` and the workcell package is now `.rscell` (`../design/robotics-io-design.md` 1.2 / F4). Both are the same zip
container, so an existing `.rspkg` file migrates by renaming it and no kit signature or layout changed. The structure,
ownership and reasoning of this record are unaffected.
