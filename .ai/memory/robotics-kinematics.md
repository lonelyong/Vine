# Robotics kinematics notes

Location: `src/robotics/core/{sdk,src}/.../kinematics/` (namespace `vn::robotics::kinematics`).
Tests: `tests/test_robotics_core/PieperIKSolverTest.cpp` and friends;
`SerialKinematics::setIKSolverType(IKSolverType::Pieper)` builds the solver from `ik_dofs_` (which
already folds the fixed transforms into the joint origins).

## Robot classes `PieperIKSolver` supports (checked one by one in the constructor; failing any means
`isValid()==false`)

- Exactly 6 joints, and every `DofInfo::origin` is MDH-representable (`tryMdhFromTransform` succeeds).
- Spherical wrist: `a₃ = a₄ = a₅ = 0` **and `d₅ = 0`** (`mdh_[3].a`, `mdh_[4].a`, `mdh_[5].a`,
  `mdh_[4].d`) - only `d₅ = 0` makes the frame4/frame5 origins coincide, which is what lets `solve()`
  treat `tool − d₆·z` as the wrist centre.
- Arm: `|sin α₁| = 1` (tolerance `kEpsSin`), `sin α₂ = 0` (α₂ = 0 **or π**), `a₂ ≠ 0`,
  **`sin α₃ ≠ 0`**, **`d₄ ≠ 0`** (otherwise θ₃ cannot be observed from the wrist-centre position, so the
  robot is really 5-DOF).
- Wrist twist: **`sin α₄ ≠ 0` and `sin α₅ ≠ 0`** (adjacent wrist axes parallel/antiparallel leaves the
  wrist with 2 DOF and makes the closed form ill-posed).

> These four checks were added on 2026-09-27 by scanning 512 discrete matrices: only `α₃/α₄/α₅ = ±90°`
> (and any angle with `sin ≠ 0`, such as ±60°/±120°) plus `d₄ ≠ 0` reproduces the generating solution
> for each case; every other combination is **silently zero solutions or a lost branch**. The old
> `solveWristDegenA4/A5` (the α₄/α₅ ≈ 0/π path) never worked for those degenerate shapes anyway, so it
> was deleted.

At most 8 solutions (2 shoulder × 2 elbow × 2 wrist); unreachable / out-of-limit / FK-rejected branches
(position and rotation ≤ 1e-4) are dropped, so there can be fewer.

## Derivation anchors that must not be changed casually

- Wrist decomposition `R_wrist = Rx(−α₃)·R₀₃ᵀ·R_target = Rz(θ₄)Rx(α₄)Rz(θ₅)Rx(α₅)Rz(θ₆)`;
  `c₅ = (cα₄cα₅ − R_wrist(2,2))/(sα₄sα₅)`.
- The arm is solved in frame1: `p_w_des = T0_fixed⁻¹·(tool − d₆z) = Rz(q₁)·v`, where `v` is the wrist
  centre in frame1. Hence `arm_v = sinα₁·z_des` (**do not subtract d₁ again**: `T0_fixed` already
  contains `Tz(d₁)`).
- `α₂ = π` only needs the "z-direction" components multiplied by `ε = cos α₂`: `wp_z = d₂ + ε(d₃ +
  d₄cα₃)`, `wy ← ε·wy`, and `Kc`'s last term becomes `2ε·d₂(d₄cα₃+d₃)`; the θ₃ equation and `Wy²` are
  invariant in ε (ε²=1).
- `pw_test` inside `solveArm` must live in the **same frame** as `p_w_des`:
  `pw_test = T0_inv·(T0T1T2·p_w4)`.

## Defects fixed on 2026-09-27 (six new cases went red before the fix)

1. `is_valid_` was never set to false (the base default is `!dofs_.empty()`) ⇒ `isValid()` was always
   true, and on a 5-DOF robot `solve()` read `dofs[5]` out of bounds. The constructor now sets false at
   the start and true at the end, and `solve()` adds a `dofs().size()!=6` guard.
2. `α₂ = π` previously gave zero solutions (the arm derivation was expanded for α₂=0).
3. A non-zero base `a₀/d₁` previously gave zero solutions (the `pw_test` frame disagreed and `arm_v`
   subtracted `d₁` twice).
4. The spherical-wrist check missed `d₅`, so `d₅≠0` gave silent zero solutions.

## Verification recipe (must run when this module changes)

- **Random FK→IK round trip**: check "the generating solution comes back + every solution's FK
  reproduces the target + the count is ≤ 8".
- **Independent numerical IK (damped least squares, multiple starts) enumerated for comparison**: only
  checking "at least one solution" would miss a whole class of failures; the analytic set must match the
  numerical set one for one. Measured: a target with 4 solutions really has only 4 reachable branches (no
  branch is lost).
- **Compliant-configuration matrix** (`PieperCompliantConfigurations` / `PieperSingularConfigurations`,
  21 cases in total): enumerate α₁∈{±90}×α₂∈{0,π}×α₃∈{±90}×α₄∈{±90}×α₅∈{±90}×a₁∈{0,0.15} (64
  combinations) plus non-90° twists, per-link parameters, and joints pinned at special values.
- **Singularities need a weak oracle**: when `θ₅ = 0/π` (folded wrist) or the wrist centre lies on the
  base z axis (`r2 = 0`, shoulder singularity) the command **cannot** be reproduced (θ₄/θ₆ or θ₁ are
  unobservable) ⇒ assert soundness only (every solution's FK reproduces the target), never "the
  generating solution is in the set". Measured: **all** failing samples of `SpecialJointConfigurations`
  had `r2 = 0`.
- Mutation counter-check: revert the four new checks, `is_valid_`, the `pw_test` frame, `arm_v`'s `d₁`
  removal one at a time and confirm the matching case goes red (verified: reverting the new checks turns
  `UnsupportedRobotsAreRejected` red).

## Iterative-interface knobs (borrowed from RobWork's `invkin`, 2026-09-27)

- `IKSolver::setCheckJointLimits(bool)` / `isCheckingJointLimits()` (default true): an explicit switch.
  With it off, `PieperIKSolver` no longer rejects out-of-limit solutions and no longer wraps by 2π (it
  returns the raw solution, still passing the FK gate); with it off, `JacobianIKSolver` can converge
  outside the limits (which also needs `setClampToBounds(false)`).
- `IterativeIKSolver`'s `maxError()` (default 1e-6, the tolerance of **each enabled task component**, not
  a norm), `maxIterations()` (150), `maxSeeds()` (8), `isClampToBounds()` (true), `constraintMask()`
  (all true). The defaults equal the old hard-coded values, so behaviour is unchanged.
- `constraintMask()` mirrors RobWork's `Target::enabled[6]`: 0-2 = x/y/z, 3-5 = rotation-vector
  components; a disabled component is zeroed in both the error vector and the Jacobian columns ⇒ IK "on
  position only" or "on orientation only" is supported.
- `KinematicsBase::ikSolver()` gained a non-const overload so these knobs can be turned through the
  workcell path.
- Not ported (deliberately): the `IKMetaSolver` / `AmbiguityResolver` layering, via-point interpolation
  and `JacobianSolverType`; nor Craig case 2 / general case 3 (`|sinα₁|≠1`) - expanding the coverage
  means writing our own numerics, not copying RobWork (its six P0s are in the conversation record).
- **Solver selection is settled: exactly one** = the `IKSolverType` enum + an internal factory
  (`SerialKinematics::setIKSolverType`). **Deliberately not done**: an injection point (RobWork-style
  "the caller holds the solver") and a factory registry - both would make "type" and "instance" two
  sources of truth, producing "the type was set but did not take effect". The companion rule:
  `KinematicsBase::setIKSolverType` resets `ik_solver_`, so **the instance always matches the reported
  type** (a subclass not overriding that virtual gets null rather than a stale solver of the wrong type);
  tuning goes through `ikSolver()` (const to read, non-const to set), which does not change "who selects
  the solver". The pin: `SerialKinematicsTest.SolverInstanceAlwaysMatchesReportedType` (make the Pieper
  branch build a Jacobian ⇒ red). A zero-joint chain still gets a matching instance (it reports
  `isValid() == false`), so "non-None type ⇒ live instance" holds for `SerialKinematics` too.

## Current joint-state and solve contracts (2026-12-02)

- `DofInfo::isBounded()` is the one answer to "is this joint limited": `lower >= upper` (the default
  0/0 included) means unbounded. The IK solvers, `KinematicsBase::validateQ`, `MotionDevice::homeQ`
  and the XML loader all call it; a default `DofInfo` therefore accepts any IK value.
- `solveIK(pose, guess)` targets the **end frame**, not the last joint: `SerialKinematics` stores the
  fixed transform after the last joint and strips it from the target. The explicit
  `(pose, end, base, state)` overload converts `end`-in-`base` into the chain base and calls the same
  virtual, so the two entry points cannot drift.
- `guess` is seed 0 of the iterative solver (clamped into the bounds; a wrong-sized guess falls back to
  zero) and the ordering reference of the Pieper solver. `maxSeeds() == 0` means "no attempt" and
  `solve` returns false.
- The return contract is "zero, one or more solutions, not an exhaustive enumeration": the iterative
  solver stops at the first converging seed; Pieper enumerates the branches it validates.
- `State` holds one `QState` per frame tree, keyed by the tree root: any frame of the tree answers
  through that state, which is what `Joint::transform(state)` and `Device::getQ/setQ` rely on; two
  disjoint trees no longer share one joint vector.
- `PieperIKSolver` rejects a non-revolute dof (a prismatic joint is not a rotation angle), and its
  limit check/snap derives the 2π wrap range from the bounds instead of assuming k ∈ {-1, 0, 1}.
- `Frame::addChild` rejects any ancestor (not only `this`): a parent cycle hangs every walk up the tree.

## Units and mutation facts (2026-12-02)

- A prismatic `DofInfo` variable is a length (millimetres in memory): `lower`/`upper`/`velocity`/`acceleration` follow
  the file unit in the XML reader/writer and are converted by `urdf2vine` (`kMmPerM`); a revolute dof's limits are
  radians and are never scaled. (`DeviceIOTest.PrismaticLimitsFollowTheFileUnit`.)
- `JacobianIKSolver`'s per-iteration prismatic step clamp is 100 mm (0.1 m), and `maxError()` is in the target pose's
  length unit - the solver works in the in-memory unit, not metres. A metre-authored clamp capped the whole 150-iteration
  budget at 15 mm. (`JacobianIKSolverTest.ALongPrismaticMoveConvergesWithinTheDefaultBudget`.)
- `Device::setQ` sums the device dof and checks the whole size before writing the first joint (a throw leaves the state
  untouched); an uninitialized device throws `std::logic_error`, a size mismatch `std::invalid_argument`.
  (`WorkcellTest.DeviceGetSetQ`.)
- `WorkcellIO` refuses to export an object mounted on an unnamed frame: the XML references the mount frame by name, and
  an empty name would reload the object on the parent's base frame.
  (`WorkcellIOTest.AnUnnamedMountFrameIsRefusedInsteadOfLost`.)

## `Device::setQ` and a fixed joint (2026-12-06)

- A real device chain ends in a 0-dof joint (a flange, a tool plate). `Device::setQ` now skips a joint whose
  `dofInfos()` is empty: `QState::setup` registers only frames that own values, so writing the 0-dof frame threw
  `QState::setQ, joint is not registered` and no device carrying a flange could be posed at all.
- `getQ` already behaved (appending an empty vector is a no-op), so the vector length stays the sum of the dofs.
- Regression: `WorkcellTest.ADeviceEndingInAFixedJointIsStillPoseable`; found by `RobotStudioTest`'s device-pose case.

## A moving joint's own fixed transform (2026-12-09)

- `Joint::transform()` composes `fixedTransform()` before each dof origin, but `SerialKinematics::init()` used to
  fold only `fixed_accum * dof.origin` into a moving frame's dofs. Every fixture that stores its link offsets in
  `<joint><origin>` (the committed IRB package, `DeviceIOTest`'s robot) therefore gave the solver an identity-origin
  chain: Pieper reported invalid and the numeric solver returned nothing.
- `SerialKinematics::init()` now multiplies the moving frame's `fixedTransform()` into `fixed_accum` first.
  Regression: `SerialKinematicsTest.AJointsOwnFixedTransformIsPartOfItsOrigin`.
- `DeviceIO` applies `metadata().ik_solver_type` as a preference: a recorded analytic type whose instance reports
  `isValid()==false` falls back to `Iterative` once (load warning), so `ikSolverType()` states the solver in use.
  `DeviceIOTest.LoadXmlFromFolder` pins the fallback; `RobotStudioTest.TheTeachingPanelSolvesThePoseItsRowsState`
  proves the IRB fixture now solves.
- Residual: multi-dof joints still fold every dof against one accumulated origin; a planar joint's later dofs cannot be
  represented that way (backlog `RS1`).
