# Robot Studio backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The product's design is `../design/robotstudio.md`. The decision behind one executable with two document types is
`../decisions/ADR-2026-12-06-robotstudio-is-one-front-end-and-two-documents.md`. The first implementation round is
that design's feature index (`F1`–`F14`); it is not listed here, because a plan with no trigger is not a backlog item.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| RS1 | The rest of device-definition editing | Every remaining definition edit goes through the same new-definition install path (`2.16`, `2.18`, `2.21`): edit a visual's shape or a link's collisions, the device metadata (including `revision`), and a multi-DoF joint's per-degree-of-freedom state; each is a kit edit plus a command, and the device document gains its undo entry. Link rename/remove, one joint's axis/limits/pose, the pose-preserving install, the material library and the visual material assignment landed in batches 5–8; link re-parenting landed in batch 9; the teaching panel's joint half landed in batch 10 (a scene surface, `3.8`) | a user needs to repair or reshape a robot beyond renaming, removing, appending or re-parenting a link, editing one joint, managing materials or assigning a visual's material | `../design/robotstudio.md` 2.16, 2.18, 2.21, 2.22 |
| RS2 | Multi-selection and a transform gizmo | A press-claiming tool over gizmo handles that writes every placement of the selected object's base frame, with an undo entry; selection grows from one object to a set | a user asks to place an object or a coordinate frame by dragging it | `../design/robotstudio.md` 2.9 |
| RS3 | Undo for both documents | The snapshot shape and its measured cost (a device snapshot is `DeviceData::clone()`; a workcell snapshot needs a decision between a per-object clone, an in-memory package and a re-read from the source), then one stack shared by both document types | a user asks to undo an edit in a session that has not been saved | `../design/robotstudio.md` 2.7, `D8` |
| RS4 | IK by dragging the TCP | The end-effector half of the reference teaching panel: a command/tool that turns a target pose into a `SerialKinematics::solveIK` call with a solver choice, applies the chosen configuration and answers the unreachable cases; the joint half is the teaching dock already (`3.8`), and this adds the device/reference-frame choice that mode needs | a user asks to pose the robot from its tool | `../design/robotstudio.md` 2.11 |
| RS5 | Collision query and display | Pair selection through `CollisionMatrix`, a detector behind the proximity interfaces, and a view layer that marks the contacting pairs; the UI waits for the backend, not the other way round | `vn::robotics::proximity` gains an FCL (or equivalent) backend | `robotics-proximity-design.md` 2.1–2.2 |
| RS6 | Rigid-object role | A part / fixture / attachment classification that the model and the IO round-trip, then the properties panel and a filter that read it | a consumer needs the classification inside a saved package | `../design/robotstudio.md` `D9` |
| RS7 | Incremental scene updates | Replace the full rebuild with per-object updates (pose-only changes, visibility-only changes) after the rebuild cost is measured on a large workcell | a measured rebuild becomes visible enough to be worth the extra state | `../design/robotstudio.md` 2.5 |
| RS8 | A batch/script front end | A console leaf over the same commands (open/edit/save a package), with the same plugin and no second command system | an automation or scripting consumer exists | `ADR-2026-12-06-robotstudio-is-one-front-end-and-two-documents.md` |
| RS9 | A save prompt in front of the close | The close question (save / discard / cancel) in front of the existing refusal: `canClose()` already refuses a dirty document that has a source, and a dirty one with no source still closes (nothing a save would keep), so what is missing is the question, not the rule | a user asks to keep a dirty edit, or closes a dirty document and expects a question | `../design/robotstudio.md` 2.7, `C10` |
| RS10 | The scanner kind and its builder | A `Scanner` factory in the kit's catalogue (one base link is not its shape: `ScannerData` carries cameras, projectors and one measurement volume, and `DeviceIO` already round-trips them) plus the surfaces the reference builder has for them; the kind stays absent from `deviceKinds()` until the factory exists | a user needs to build a scanner definition instead of opening one | `../design/robotstudio.md` 2.23 |
| RS16 | Link roles (camera / projector) on a link | The subject of the link list's kind column (`3.13`): a role the model carries and `DeviceIO` round-trips, then the column and the information panel's facts state it. The model has no such field today - `ScannerData` carries cameras and projectors as its own objects (`RS10`) - so the column states an ordinary link until it exists | a definition carries a camera or a projector link, or `RS10` lands and its builder states them | `../design/robotstudio.md` 3.13, 2.23 |
