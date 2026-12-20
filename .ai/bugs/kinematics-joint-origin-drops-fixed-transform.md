# Bug: `SerialKinematics` dropped a moving joint's own fixed transform from the solver chain

- **Status**: Fixed (2026-12-09); `SerialKinematicsTest.AJointsOwnFixedTransformIsPartOfItsOrigin` and the GUI case `TheTeachingPanelSolvesThePoseItsRowsState` cover it.
- **Found**: 2026-12-09, when end-effector teaching on the committed IRB package returned no solution for a pose its own configuration reaches.
- **Module**: `src/robotics/core/kinematics`, `src/robotics/io`
- **Files**: `SerialKinematics.cpp`, `DeviceIO.cpp`

## Symptom and impact

`solveIK` returned zero solutions for every target on a loaded device whose joint offsets live in
`<joint><origin>`. Pieper's structural check reported the chain invalid and the numeric solver converged to nothing,
so no surface could pose the robot from its tool even though the exact pose was reachable by construction.

## Root cause

`Joint::transform()` composes `fixedTransform()` before each dof's origin:

```
tf = fixedTransform();
for each dof: tf = tf * dof.origin * motion(dof);
```

`SerialKinematics::init()` accumulated `fixed_accum` for frames with no dofs, then folded it into a moving frame's
`dof.origin` - without multiplying in that frame's own `fixedTransform()`. The solver therefore modelled a different
chain from the one the frames pose. The committed IRB package stores the arm geometry in `<joint><origin>` and leaves
each `<dof>` origin at identity, which turned every solver origin into identity: Pieper was invalid and the Jacobian
solver had nothing to converge on.

## The second half: an unusable analytic solver disabled IK

`DeviceIO` restored `metadata().ik_solver_type` unconditionally. A file naming Pieper kept a solver whose `isValid()`
was false, so the device reported an IK type but produced no solution. The loader now applies the recorded type and,
when the analytic solver reports itself invalid for the chain, falls back to `Iterative` once with a load warning.
`ikSolverType()` therefore states the solver in use, not only the file's word.

## Fix

- `SerialKinematics::init()` multiplies a moving frame's `fixedTransform()` into `fixed_accum` before folding it into
  each of the frame's dof origins, matching `Joint::transform()`.
- `DeviceIO` normalizes a recorded analytic type the chain cannot honour to `Iterative`.
- The IO case that pinned the old answer now states the new rule (`DeviceIOTest.LoadXmlFromFolder`).

## Verification

- `SerialKinematicsTest.AJointsOwnFixedTransformIsPartOfItsOrigin`: the solver origin carries the joint offset, and the
  FK -> IK round trip returns a solution.
- `DeviceIOTest.LoadXmlFromFolder`: a two-joint chain recording Pieper loads as Iterative and the instance is valid.
- `RobotStudioTest.TheTeachingPanelSolvesThePoseItsRowsState`: the IRB fixture's end pose is solved and written.

## Residual

- Multi-dof joints: every dof of one joint is still folded against the same accumulated origin, so a planar joint's
  second dof cannot be represented as a fixed origin and stays outside IK (`RS1`).
