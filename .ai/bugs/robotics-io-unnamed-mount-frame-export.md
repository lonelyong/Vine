# Bug: a workcell save silently relocates an object mounted on an unnamed frame

- **Status**: Fixed (2026-12-02); `WorkcellIOTest.AnUnnamedMountFrameIsRefusedInsteadOfLost` covers it.
- **Found**: 2026-12-02
- **Module**: `src/robotics/io`
- **Files**: `WorkcellIO.cpp`

## Symptom and impact

A `SceneObject` may be mounted on any frame of another object, including a joint frame a programmatic `DeviceData` left
unnamed. The workcell XML references a mount frame by name. The writer wrote the empty name, and the loader ignores an
empty `parent_frame`, so save -> load re-mounted the object on the parent's base frame: same file, silently different
pose, no warning.

## Root cause

`exportObject` wrote `parent_frame` whenever the mount frame was not the parent's base frame, without checking that the
frame can be named (`WorkcellIO.cpp`). The load side cannot distinguish "no mount-frame attribute" from "empty name", so
an unnameable mount point has no representation in the format.

## Fix

The export refuses an object mounted on an unnamed frame with `std::runtime_error` naming the object and its parent,
instead of writing a reference that cannot round-trip. The workcell design page (F2) states the rule.

## Verification

- `WorkcellIOTest.AnUnnamedMountFrameIsRefusedInsteadOfLost`: a robot whose only joint is unnamed has a table mounted on
  its end frame; `savePkg` throws. Before the fix the save succeeded, and a reload put the table on the robot's base
  frame.

## Design constraints

- `G4`: a reference the format cannot express must fail loudly, not degrade to a different meaning.
- `G6`: the loader's "empty attribute means absent" rule is the writer's obligation, not its excuse.
