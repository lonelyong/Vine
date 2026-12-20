# Bug: a rejected Device::setQ leaves the leading joints written

- **Status**: Fixed (2026-12-02); `WorkcellTest.DeviceGetSetQ` covers it.
- **Found**: 2026-12-02
- **Module**: `src/robotics/core/workcell`
- **Files**: `Device.cpp`, `Device.hpp`

## Symptom and impact

`Device::setQ(q, state)` with a vector whose size does not match the device dof is documented to throw
`std::invalid_argument`, but the check ran inside the write loop: the joints before the mismatch were already written
into the state. A caller that catches the exception and keeps running observes a half-applied configuration - on a
two-joint device a vector of length one wrote joint 1 and left joint 2 untouched.

The invalid-device case threw `std::runtime_error` without documenting it.

## Root cause

Per-joint bounds (`offset + dof > q.size()`) were checked as the loop advanced, so validation and mutation were
interleaved (`Device.cpp`). The loop also re-derived the expected total as it went, which is why the size error could
only be discovered after some joints had been written.

## Fix

The expected dof is summed over the joints and compared with `q.size()` before the first write, so a rejected vector
leaves the state untouched. An uninitialized device now throws `std::logic_error` (calling a setter on a device with no
joints is a programming error), and the header documents both exceptions.

## Verification

- `WorkcellTest.DeviceGetSetQ`: after `setQ({1.5, -2.0})`, `setQ({9.0})` throws and `getQ` still returns `{1.5, -2.0}`;
  before the fix the state was `{9, -2}`. An uninitialized device throws `std::logic_error` for the empty vector (which
  matches its zero dof, so only the state check can throw).

## Design constraints

- `G10`: a mutating call must say what it leaves behind when it fails; half-applied state is a cost the caller cannot
  see.
- `G4`: the exception type and the documented contract are the same fact.
