# Bug: the initial `guess` never reaches any IK solver

- **Status**: Fixed (2026-12-02); `SerialKinematicsTest.TheInitialGuessReachesTheSolver` and `JacobianSeededTest.TheGuessIsTheFirstSeed` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `KinematicsBase.hpp`, `SerialKinematics.cpp`, `JacobianIKSolver.hpp`, `JacobianIKSolver.cpp`, `PieperIKSolver.hpp`

## Symptom and impact

Callers pass an initial joint-state guess to `solveIK`, but the result is identical for every
guess. For a redundant robot this removes the only way to steer the solver towards a preferred
branch or posture.

The documentation is self-contradictory: `KinematicsBase.hpp:222-229` says the guess is "used by
iterative solvers", while `SerialKinematics.hpp:37-44` says it is unused and kept for API
compatibility.

## Root cause

`SerialKinematics::solveIK` ignores `guess` and calls the only available solver entry point:

```114:122:src/robotics/core/src/kinematics/SerialKinematics.cpp
std::vector<Q> SerialKinematics::solveIK(const math::Isometry3d& pose, const Q& guess) const
{
    ...
    ik_solver_->solve(pose, solutions);
    return solutions;
}
```

`JacobianIKSolver` declares only the unseeded overload (`JacobianIKSolver.hpp:17`) and always
starts from zero plus deterministic random restarts (`JacobianIKSolver.cpp:331-358`).
`PieperIKSolver` has a seeded overload (`PieperIKSolver.hpp:66`) but it is unreachable from
`KinematicsBase`.

## Suggested fix

Add a virtual seeded `solve(target, solutions, seed)` to `IKSolver`, implement it in both concrete
solvers (for the Jacobian solver, make seed 0 the caller's guess instead of zero), and forward
`guess` from `KinematicsBase`/`SerialKinematics`. If the guess is intentionally unsupported, remove
it from every signature and document that choice in one place.

## Verification plan

- A redundant robot with two valid branches: seeded solves from two different guesses converge to
  solutions closest to their respective seeds.
- `PieperIKSolver`'s existing seed-ordering test runs through `KinematicsBase::solveIK` as well.
