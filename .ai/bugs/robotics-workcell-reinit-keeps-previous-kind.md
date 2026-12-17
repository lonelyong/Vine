# Bug: re-initializing a device with an unkinded definition kept the previous kind

- **Status**: Fixed (2026-12-17); `WorkcellTest.ReinitRestoresTheSubclassDefaultKind` covers it.
- **Found**: 2026-12-17
- **Module**: `src/robotics/core/workcell`
- **Files**: `Device.hpp`, `Device.cpp`

## Symptom and impact

`Device::initDevice()` states that when a definition does not name a device kind (`DeviceData::kind == Other`), the
subclass default stands. It only assigned `device_kind_` when the definition named a kind, so a previously initialized
`MotionDevice` that had been given `DeviceKind::Manipulator` kept reporting `Manipulator` after re-initializing with a
definition whose kind is `Other`.

## Root cause

The subclass default was stored only in `device_kind_`, the same field a definition overwrites; after the first
definition named a kind, the default was lost. `setDeviceKind()` (used by `Scanner`'s constructor) also wrote only
that field.

## Fix

`setDeviceKind()` now records the subclass default in `default_device_kind_` and sets the current value; `initDevice()`
resets `device_kind_` to the subclass default before applying a definition's named kind. A null definition and a
definition with `kind == Other` both leave the subclass default.

## Verification

- `WorkcellTest.ReinitRestoresTheSubclassDefaultKind`: a `MotionDevice` initialized with `kind = Manipulator` reports
  `Manipulator`; re-init with `makeRobotData()` (kind `Other`) reports `Other`; a `Scanner` with a silent definition
  reports `Scanner`.

## Design constraints

- `G1`: "the subclass default" and "the definition's kind" were two facts sharing one field; they are now separate.
- `G4`: the header's statement that a silent definition leaves the subclass default stands is now true on re-init too.
