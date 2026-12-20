# Bug: `SerialKinematics::solveIK` ignores fixed transforms after the last joint

- **Status**: Fixed (2026-12-02); `SerialKinematicsTest.FixedToolFrameAfterTheLastJointIsCompensated` and `SerialKinematicsTest.ExplicitFrameOverloadCompensatesTheSameWay` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `SerialKinematics.cpp`, `SerialKinematics.hpp`, `KinematicsBase.cpp`

## Symptom and impact

The header states that `pose` is the target pose of the **end frame** in the chain base
(`SerialKinematics.hpp:37-44`), but the solver only solves to the last joint's output frame.
When the chain ends with a fixed tool frame (for example `MotionDevice` uses `getEnd(0)`),
`solveIK(pose)` returns a configuration whose end frame misses the requested target.

The two `solveIK` overloads disagree: the base-class overload that takes `end`/`base`/`state`
compensates for this transform (`KinematicsBase.cpp:68-79`), while the virtual one does not.

## Root cause

`SerialKinematics::init` accumulates fixed frames into `fixed_accum`, but the accumulation after
the last joint is never stored:

```75:93:src/robotics/core/src/kinematics/SerialKinematics.cpp
    for (const auto* const frame : chain) {
        if (frame->dofInfos().empty()) {
            fixed_accum = fixed_accum * frame->fixedTransform();
            continue;
        }
        ...
        // 该运动关节之后的固定变换重新累积
        fixed_accum = math::Isometry3d{};
    }
```

`solveIK` then forwards `pose` unchanged:

```114:122:src/robotics/core/src/kinematics/SerialKinematics.cpp
std::vector<Q> SerialKinematics::solveIK(const math::Isometry3d& pose, const Q& guess) const
{
    ...
    ik_solver_->solve(pose, solutions);
    return solutions;
}
```

## Suggested fix

Capture the transform from the last joint to the end frame in `init` (and optionally the transform
from the base to the first joint's parent), and compose it into the target inside `solveIK`.
Both overloads should route through one target-conversion helper so they cannot drift again.

## Verification plan

- Chain `base -> revolute joint -> fixed tool frame` with a non-identity tool transform.
- Build `target = FK(q_known)` for the end frame; `solveIK(target)` must return `q_known` among its
  solutions.
- Add the same assertion through `KinematicsBase::solveIK(pose, end, base, state)` and compare the
  two result sets.
