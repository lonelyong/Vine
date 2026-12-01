# Bug: the header promises a live solver for every non-`None` `IKSolverType`, but the rule only forbids a stale one

- **Status**: Fixed (2026-12-02); `SerialKinematicsTest.FixedChainHasZeroDof` and `SerialKinematicsTest.SolverInstanceAlwaysMatchesReportedType` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `KinematicsBase.hpp`, `KinematicsBase.cpp`, `SerialKinematics.cpp`

## Symptom and impact

`KinematicsBase.hpp:152-162` says the type is the only source of truth, `ikSolver()` "always refers to
a solver of this type (null when the type is `None`)", and that is why foreign solver instances are
not supported. The recorded design rule is weaker: `.ai/memory/robotics-kinematics.md:90-98` says
`KinematicsBase::setIKSolverType` only resets `ik_solver_`, so the instance is **never stale**, while
a subclass that does not override the virtual gets null rather than a wrong-typed solver.

The concrete mismatch is the zero-DOF chain: `SerialKinematics::init` returns before the factory
runs, leaving `ikSolverType() == Iterative` with `ikSolver() == nullptr`. A caller following the
header sees a non-`None` type and a null solver, and `solveIK` silently returns an empty result.

## Root cause

```7:14:src/robotics/core/src/kinematics/KinematicsBase.cpp
void KinematicsBase::setIKSolverType(IKSolverType type)
{
    default_ik_solver_type_ = type;
    ik_solver_.reset();
}
```

Recreation lives in the override (`SerialKinematics.cpp:102-112`); the early return that skips it
is at `SerialKinematics.cpp:26-28`. Two statements of the invariant now disagree: the header
requires a matching live instance, the design memory requires only that a wrong-typed instance
never survives.

## Suggested fix

State one rule in one place: either narrow the header contract to "never stale; null until a
subclass creates the solver" (and document the zero-DOF case), or move solver creation into the
base/factory so the stronger header contract becomes true for every subclass and for zero-DOF
chains. Since solver selection is deliberately a single enum plus one factory, prefer the latter
only if it keeps "type" and "instance" from becoming two sources of truth.

## Verification plan

- `SerialKinematicsTest.SolverInstanceAlwaysMatchesReportedType` still passes for all three types.
- Derive a minimal subclass that does not override the setter; assert the contract chosen above,
  not an assumed one.
- Construct a zero-DOF `SerialKinematics`; assert its `ikSolverType()` / `ikSolver()` pair obeys the
  same contract.

## Design constraints

- `G1`: one question ("which solver is active") must have one answer, not a header contract and a
  design-memory contract.
- `G4`: the null case is a failure mode of the public API and must mean what its documentation says.
