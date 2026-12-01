# Bug: prismatic joint FK applies a 180° X rotation instead of identity

- **Status**: Fixed (2026-12-02); `JacobianPrismaticTest.ATargetFromAPrismaticJointKeepsTheIdentityRotation` and `JacobianPrismaticTest.ARevoluteJointAfterAPrismaticOneTurnsAboutTheSameAxis` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `JacobianIKSolver.cpp`, `tests/test_robotics_core/JacobianIKSolverTest.cpp`

## Symptom and impact

Any chain containing a prismatic DOF produces wrong downstream frame poses. After the first
prismatic joint the end-effector orientation, the geometric Jacobian and the IK result are all
wrong, even when the joint itself only translates.

## Root cause

`Quatd` stores `(x, y, z, w)` and its identity is `(0, 0, 0, 1)` (`Quaternion.hpp:18-20,52-57`),
but `solveFromSeed` uses `(1, 0, 0, 0)` as the rotation part of the prismatic joint transform:

```178:184:src/robotics/core/src/kinematics/JacobianIKSolver.cpp
            if (dofs[i].type == DofType::PrismaticJoint) {
                const double d = q[i];
                T              = T * math::Isometry3d(math::Point3d(dofs[i].axis.x * d, dofs[i].axis.y * d, dofs[i].axis.z * d), math::Quatd(1, 0, 0, 0));
            }
            else {
                T = T * math::Isometry3d(math::Point3d(0, 0, 0), math::Quatd(q[i], dofs[i].axis));
            }
```

That quaternion is a 180° rotation about X.

The existing tests hide the defect: `JacobianIKSolverTest.cpp:48,71,74,99,174,377` also use
`Quatd(1, 0, 0, 0)` as "identity", and the planar cases only assert XY position, so a flipped
world Z axis is invisible. There is no prismatic joint in any kinematics test.

## Suggested fix

Use `math::Quatd()` (or `math::Quatd(0, 0, 0, 1)`) for the prismatic joint rotation. Correct the
test fixtures to use a real identity quaternion and add prismatic cases that assert both
translation and unchanged orientation.

## Verification plan

- A single prismatic joint along X at `q = 0.3`: FK translation is `(0.3, 0, 0)` and the rotation
  stays identical to the origin's rotation.
- A revolute joint after a prismatic joint: FK orientation matches an independent FK helper built
  with `Isometry3d(Point3d(...), Quatd())`.
- `solveIK(target)` on such a chain recovers the expected joint values.
