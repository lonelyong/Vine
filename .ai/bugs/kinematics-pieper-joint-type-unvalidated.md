# Bug: `PieperIKSolver` accepts prismatic joints and treats them as revolute

- **Status**: Fixed (2026-12-02); `PieperRobotClass.PrismaticJointIsRejected` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `PieperIKSolver.cpp`

## Symptom and impact

The constructor validates only the MDH structure of each `DofInfo::origin`; it never checks
`DofInfo::type`. A prismatic DOF whose fixed origin happens to be MDH-representable is accepted as
a "6-DOF spherical-wrist robot", and its joint variable is then fed to `mdhToTransform` as a
rotation angle. The returned solutions do not reproduce the requested target.

## Root cause

```35:43:src/robotics/core/src/kinematics/PieperIKSolver.cpp
    if (dofs.size() != 6)
        return;

    for (int i = 0; i < 6; ++i) {
        auto mdh_opt = tryMdhFromTransform(dofs[i].origin);
        if (!mdh_opt)
            return;
        mdh_[i] = *mdh_opt;
    }
```

The class documentation says every joint must be MDH-representable, but does not require
`DofType::RevoluteJoint`; `tools/urdf2vine` can produce prismatic DOFs.

## Suggested fix

Reject the solver when any `dofs[i].type != DofType::RevoluteJoint`, leaving `is_valid_ == false`.
Add the check to the class documentation next to the other preconditions.

## Verification plan

- Build a 6-DOF descriptor set with one prismatic DOF and an identity/rotational `origin`.
- `PieperIKSolver::isValid()` returns false and `solve(...)` returns false with an empty output.
- A valid all-revolute robot is still accepted.
