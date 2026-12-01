# Bug: `solveIK` promises all feasible solutions but the iterative solver returns one

- **Status**: Fixed (2026-12-02); `KinematicsBase.hpp` and `SerialKinematics.hpp` now state one rule: zero, one or more solutions, not an exhaustive enumeration.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `KinematicsBase.hpp`, `SerialKinematics.hpp`, `SerialKinematics.cpp`, `JacobianIKSolver.cpp`

## Symptom and impact

`KinematicsBase::solveIK` documents `@return All feasible joint-state solutions`
(`KinematicsBase.hpp:222-229`), and `SerialKinematics::solveIK` repeats "All feasible joint-state
solutions" (`SerialKinematics.hpp:42-44`). The Jacobian solver stops at the first seed that
converges and explicitly fills at most one entry (`JacobianIKSolver.cpp:305-317,341-357`), which
the concrete class documents but the base interface does not. A caller going through
`KinematicsBase`/`MotionDevice` cannot rely on the documented multiplicity.

## Root cause

```305:317:src/robotics/core/src/kinematics/JacobianIKSolver.cpp
/*
 * Tries up to maxSeeds() random-restart configurations.  Returns as soon
 * as the first valid IK solution is found ... The `solutions` vector receives at most
 * one entry.
 */
bool JacobianIKSolver::solve(const math::Isometry3d& target, std::vector<Q>& solutions) const
```

The base contract was written for analytic enumeration and never narrowed for the iterative
backend; `SerialKinematics::solveIK` forwards whatever the solver produced
(`SerialKinematics.cpp:114-122`).

## Suggested fix

Pick one contract and put it in the header: either "one feasible solution (fast path)" for both
interfaces and rename/adjust the return documentation, or continue all seeds and deduplicate into
a full list when the caller asks for enumeration. The first option matches the current real-time
behaviour and the Pieper path can still return multiple branches if the header says "zero, one or
several".

## Verification plan

- A redundant robot seeded to a solvable target: assert the documented count (one under the fast
  contract; all distinct branches under the enumeration contract).
- Both `KinematicsBase.hpp` and `SerialKinematics.hpp` state the same multiplicity rule.

## Design constraints

- `G4`: the return-value contract must match what every concrete solver actually does.
- `G6`: two headers must not describe one call with two different multiplicities.
