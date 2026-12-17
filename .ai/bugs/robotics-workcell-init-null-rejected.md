# Bug: a null definition threw in MotionDevice::init / Scanner::init instead of clearing

- **Status**: Fixed (2026-12-17); `WorkcellTest.InitWithANullDefinitionClearsTheDevice` covers it.
- **Found**: 2026-12-17
- **Module**: `src/robotics/core/workcell`
- **Files**: `MotionDevice.cpp`, `Scanner.cpp`

## Symptom and impact

`Device::init(std::unique_ptr<DeviceData>)` documents a null definition as "leave the device uninitialized", but
`MotionDevice::init(nullptr)` and `Scanner::init(nullptr)` threw
`std::logic_error: Device::initDevice, no base link found` instead. A caller following the base contract to clear a
device got an exception and kept the old definition.

## Root cause

`MotionDevice::asMotionData()` and `Scanner::asScannerData()` wrapped a null definition into a freshly allocated empty
`MotionDeviceData` / `ScannerData` (`if (raw) { ... }` around the base copy made the null case produce an empty
derived object). `Device::initDevice()` saw a non-null definition with no links and rejected it. The wrap also
released the input pointer before allocating, so an allocation failure leaked the original definition.

## Fix

A null definition now returns `nullptr` from `asMotionData` / `asScannerData` and reaches `Device::initDevice(nullptr)`
unchanged, which clears links, joints, ends and the definition; `MotionDevice::initMotion` then resets `kinematics_`
and `home_q_`, and `Scanner::initScanner` clears its views. The down-cast path is RAII-clean (no `release()` +
`delete` with an allocation in between).

## Verification

- `WorkcellTest.InitWithANullDefinitionClearsTheDevice`: a two-joint `MotionDevice` and a `Scanner` with one camera
  are initialized, re-initialized with `nullptr` (no throw, `isValid() == false`, kinematics null, links/joints empty,
  scanner views empty), and the motion device can be initialized again afterwards.

## Design constraints

- `G4`: the base header states the null contract; a derived device cannot silently answer another rule.
- `G10`: an ownership transfer whose wrap allocates must not leak on allocation failure.
