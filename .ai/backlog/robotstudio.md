# Robot Studio backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The product's design is `../design/robotstudio.md`. The decision behind one executable with two document types is
`../decisions/ADR-2026-12-06-robotstudio-is-one-front-end-and-two-documents.md`. The first implementation round is
that design's feature index (`F1`–`F11`); it is not listed here, because a plan with no trigger is not a backlog item.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| RS1 | Device-definition editing | A draft that owns a mutable copy of `DeviceData` (links, joints, DoF, visuals, collisions, materials, metadata, additional parameters), validated, then handed to `Device::init()` as one replacement; commands to add/remove a link, add/remove a joint, set a DoF limit and bind a visual; the device document gains its first real edits and its undo entry | a user needs to build or repair a robot in this product instead of only using one | `../design/robotstudio.md` 1.3, 2.7 |
| RS2 | Multi-selection and a transform gizmo | A press-claiming tool over gizmo handles that writes every placement of the selected object's base frame, with an undo entry; selection grows from one object to a set | a user asks to place an object or a coordinate frame by dragging it | `../design/robotstudio.md` 2.9 |
| RS3 | Undo for both documents | The snapshot shape and its measured cost (a device snapshot is `DeviceData::clone()`; a workcell snapshot needs a decision between a per-object clone, an in-memory package and a re-read from the source), then one stack shared by both document types | a user asks to undo an edit in a session that has not been saved | `../design/robotstudio.md` 2.7, `D8` |
| RS4 | IK by dragging the TCP | A command/tool that turns a target pose into a `SerialKinematics::solveIK` call with a solver choice, applies the chosen configuration and answers the unreachable cases | a user asks to pose the robot from its tool | `../design/robotstudio.md` 2.11 |
| RS5 | Collision query and display | Pair selection through `CollisionMatrix`, a detector behind the proximity interfaces, and a view layer that marks the contacting pairs; the UI waits for the backend, not the other way round | `vn::robotics::proximity` gains an FCL (or equivalent) backend | `robotics-proximity-design.md` 2.1–2.2 |
| RS6 | Rigid-object role | A part / fixture / attachment classification that the model and the IO round-trip, then the properties panel and a filter that read it | a consumer needs the classification inside a saved package | `../design/robotstudio.md` `D9` |
| RS7 | Incremental scene updates | Replace the full rebuild with per-object updates (pose-only changes, visibility-only changes) after the rebuild cost is measured on a large workcell | a measured rebuild becomes visible enough to be worth the extra state | `../design/robotstudio.md` 2.5 |
| RS8 | A batch/script front end | A console leaf over the same commands (open/edit/save a package), with the same plugin and no second command system | an automation or scripting consumer exists | `ADR-2026-12-06-robotstudio-is-one-front-end-and-two-documents.md` |
| RS9 | A save prompt and a refusing close | The close question (save / discard / cancel) and a `canClose()` that refuses a dirty document with a source, once the prompt exists to answer it | a user asks to keep a dirty edit, or closes a dirty document and expects a question | `../design/robotstudio.md` 2.7, `C10` |
