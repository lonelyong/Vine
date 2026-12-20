# Bug: getQ shifted later joints when a state registered only a subtree

- **Status**: Fixed (2026-12-17); `SerialKinematicsTest.GetQReadsAnAbsentJointAsZeroWithoutShiftingTheRest` and
  `WorkcellTest.GetQKeepsOneSlotPerDofWhenAJointIsAbsentFromTheState` cover it.
- **Found**: 2026-12-17
- **Module**: `src/robotics/core/kinematics`, `src/robotics/core/workcell`
- **Files**: `KinematicsBase.cpp`, `Device.cpp`

## Symptom and impact

`State::setup(frame)` documents that the state is stored under the tree root and a middle frame registers only its own
subtree (`State.hpp`). Reading such a state through `KinematicsBase::getQ` or `Device::getQ` returned the values that
did arrive in the wrong slots: `{0.4, 0.7, 0}` instead of `{0, 0.4, 0.7}` for a three-joint chain whose first joint
was not registered. A device whose state was never set up returned an empty vector from `Device::getQ` while
`KinematicsBase::getQ` returned a zero vector of the right length — two answers to one question.

## Root cause

`KinematicsBase::getQ` advanced its write offset by `jq.size()` (the count of values the state returned) instead of
the joint's `dofInfos().size()`. An unregistered joint returns an empty `Q`, so the offset stood still and the next
joint was written into the previous slot. `Device::getQ` appended only the values `QState::getQ` returned, so an
absent joint shortened the vector and shifted every following joint.

## Fix

Both implementations now advance by the joint's dof count and keep its slot: an absent joint reads zero. `Device::getQ`
skips a 0-dof (fixed) joint exactly as `setQ` does, so the result has one entry per degree of freedom.

## Verification

- `SerialKinematicsTest.GetQReadsAnAbsentJointAsZeroWithoutShiftingTheRest`: a chain of three 1-dof joints, a
  never-set-up state reads `{0, 0, 0}`; a state set up on the middle frame then `kin.getQ(state) == {0, 0.4, 0.7}`.
- `WorkcellTest.GetQKeepsOneSlotPerDofWhenAJointIsAbsentFromTheState`: a two-joint `MotionDevice` in a workcell;
  an unset state reads `{0, 0}`; a state set up on the second joint reads `{0, 0.5}`.

## Design constraints

- `G1`: the slot of a joint in the flat joint vector is its chain position, not the count of values present.
- `G4`: `KinematicsBase::getQ` and `Device::getQ` state the same zero-for-absent rule in their headers.
