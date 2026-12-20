# Bug: re-initializing a mounted device leaves children attached to destroyed frames

- **Status**: Fixed (2026-12-01); `WorkcellTest.ReinitReparentsMountedObjects` and
  `WorkcellTest.RejectedReinitKeepsTheDeviceAndMountedObjects` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/workcell`
- **Files**: `Device.cpp`, `Device.hpp`

## Symptom and impact

Devices may be mounted on another device's end/joint frame (`WorkcellTest.cpp:134`). Calling
`initDevice` again replaces `owned_data_`, which owns the `Link`/`Joint` objects and therefore the
joint and end frames. `frames_` is then reset to just the base frame. A scene object mounted on one
of those old frames still has its `baseFrame()->parent()` pointing into freed memory; frame-tree
walks such as `frameInWorld`, `allFrames()` and IK target conversion then read freed memory.
The documented invariant says a parent must outlive its children and the workcell detaches them
when a device is removed, but re-init is not removal.

## Root cause

`initDevice` released the current definition before the replacement was validated (pre-fix code):

```cpp
void Device::initDevice(std::unique_ptr<DeviceData> data)
{
    ...
    owned_data_ = std::move(data);
    ...
    frames_.clear();
    frames_.push_back(base_frame_.get());
```

`SceneObject::base_frame_` is owned separately (`SceneObject.hpp:179-201`), so the base frame
survives, but the joint/end frames do not. Three borrowers were left pointing at freed memory:

1. A scene object mounted on one of those frames kept `baseFrame()->parent()` at the destroyed
   joint, so `frameInWorld`, `allFrames()` and the ancestry queries dereferenced freed memory.
2. Even with no object mounted, the surviving base frame kept the destroyed first joint in
   `children_` (`Frame` has no destructor that unlinks a frame from its parent), so the next
   `Workcell::allFrames()` walk read the freed joint.
3. Because the release preceded validation, a **rejected** re-init also destroyed the old
   definition while `MotionDevice::kinematics_` and `Scanner::cameras_` still borrowed its frames.

## Fix

`Device::initDevice` now validates and builds the new link/joint/frame set in locals first, and only
commits after the build succeeded. On commit, before `owned_data_` is replaced:

- every scene object whose base frame hangs directly on a frame of the old definition is re-parented
  onto the device base frame (`Workcell::changeObjectParent`); the base frame is owned by the
  `SceneObject` and survives the reconfiguration;
- every old joint frame is unlinked from its parent (`Frame::removeChild`), so no surviving frame
  holds a pointer to a destroyed joint;
- old links drop their device back-pointer, then the new joints are attached to the new chain.

A rejected definition now leaves the device unchanged instead of half-released; `Device::init`
states that contract. Rejecting every re-init of a mounted device was not chosen:
`Workcell::removeObject` already answers "the mount frame is going away" by re-parenting, so
re-init follows the same rule (`G6`) and keeps in-place model replacement usable without a new
capability (`G8`).

## Verification

- `WorkcellTest.ReinitReparentsMountedObjects`: mounts a scanner on `getEnd(0)`, re-initializes the
  device, then checks the scanner is re-parented to the base frame, the frame tree holds only the
  new definition's frames plus the scanner, and `Frame::frameInWorld` runs on the scanner base frame
  and the new end frame. Before the fix this test failed at `parentObject()` and then segfaulted while
  walking the freed joint.
- `WorkcellTest.RejectedReinitKeepsTheDeviceAndMountedObjects`: a re-init whose definition names no
  child link throws and leaves `isValid()`, the definition, the kinematics and the mounted scanner
  untouched.

## Design constraints

- `G10`: a reconfiguration path must cost the lifetime of every borrowed frame pointer it
  invalidates.
- `G4`: the re-init contract must say what happens to mounted children.
