# Bug: a prismatic joint's step clamp is 1000x too small for the millimetre model

- **Status**: Fixed (2026-12-02); `JacobianIKSolverTest.ALongPrismaticMoveConvergesWithinTheDefaultBudget` covers it.
- **Found**: 2026-12-02
- **Module**: `src/robotics/core/kinematics`
- **Files**: `JacobianIKSolver.cpp`, `IterativeIKSolver.hpp`

## Symptom and impact

`solve()` on a chain with a prismatic joint fails for any travel beyond about 15 mm, however reachable the target. The
default budget is 150 iterations per seed and 8 seeds; every iteration moves the prismatic variable by at most 0.1 of
the pose's length unit, so the whole budget covers 15 units. A linear axis (positioner, external axis, scanner slide)
built from a millimetre device can therefore never solve a normal target, and the failure is silent: the solver returns
an empty solution set, indistinguishable from an unreachable pose.

## Root cause

`kMaxLinearStep = 0.1` is documented as metres, but the library's in-memory length unit is the millimetre (`DofInfo`
origins and limits, `Frame` transforms, `MotionDevice` bounds). For a prismatic dof the DLS increment `dq` is a length
in that same unit, so the clamp has to be a millimetre value: 0.1 m = 100 mm. As written it capped each step at 0.1 mm
(`JacobianIKSolver.cpp:24`).

The tolerance doc carried the same assumption: `IterativeIKSolver::maxError()` said "metres", while it is compared
against the target pose's components, which are millimetres in memory.

## Fix

The clamp is `100.0` mm (0.1 m), and every step constant now states its unit. `maxError()` documents the unit the
comparison actually uses instead of metres.

## Verification

- `JacobianIKSolverTest.ALongPrismaticMoveConvergesWithinTheDefaultBudget`: one prismatic dof, `maxSeeds(1)`, target
  250 mm. Before the fix `solve` returned false (the 150-iteration budget ended at 15 mm); after the fix it returns the
  target.
- The existing metre-scale solver tests still pass: the larger clamp only removes an artificial restriction, it never
  enlarges a step the DLS itself wanted to take.

## Design constraints

- `G10`: a step limit is a physical quantity; costing it needs its unit, or it silently changes meaning with the model's
  unit.
- `G4`: the tolerance knob's documented unit and the compared quantity must be the same fact.
