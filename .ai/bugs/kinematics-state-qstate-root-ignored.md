# Bug: `State::qstate(root)` ignores its root and stores only one `QState`

- **Status**: Fixed (2026-12-02); `StateTest.SeparateFrameTreesKeepSeparateJointValues` and `StateTest.AnyFrameOfATreeAnswersThroughTheTreesState` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `State.hpp`, `KinematicsBase.cpp`

## Symptom and impact

A `State` is documented as carrying one `QState` per device, keyed by the device's base frame
(`State.hpp:14-20`). In fact it holds a single `QState`, and both `qstate` overloads ignore the
`root` argument. Two devices sharing one `State` therefore read and write the same joint values;
`KinematicsBase::setQ/getQ` pass `common_base_` (`KinematicsBase.cpp:82-103`) with no effect.

## Root cause

```41:57:src/robotics/core/sdk/vine/robotics/kinematics/State.hpp
    QState& qstate(const Frame* root)
    {
        return qstate_;
    }
    ...
  private:
    QState qstate_;
```

`setup(root_frame)` also rebuilds this single state each time, so setting up a second device wipes
the first one.

## Suggested fix

Either store `std::unordered_map<const Frame*, QState>` (create on demand in `qstate(root)` and
`setup(root)`), or narrow the API and documentation to a single device and remove the unused
`root` parameters.

## Verification plan

- Two devices rooted at different frames in one `State`: `setQ` on one does not change `getQ` on
  the other.
- `copyFrom` merges only joints shared between the two states, as its documentation says.
