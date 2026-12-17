# Robotics kinematics notes

Location: `src/robotics/core/{sdk,src}/.../kinematics/` (namespace `vn::robotics::kinematics`).
Tests: `tests/test_robotics_core/PieperIKSolverTest.cpp` and friends; `tests/test_robotics_io/DeviceIOTest.cpp`
loads the committed IRB package and pins its recorded Pieper solver. `SerialKinematics::setIKSolverType(IKSolverType::Pieper)`
builds the solver from `ik_dofs_` (effective origins: fixed frames are folded in, and a multi-dof frame's fixed
transform belongs to its FIRST dof only).

## Axis and origin vocabulary

- `DofInfo::axis` is a unit direction in the dof's own input frame; `Joint::transform` applies
  `origin * Rot(axis, q)`. The IKSolver constructor normalizes its stored axes, `Joint::transform` normalizes a
  prismatic axis defensively, and `XmlIOBase` normalizes axis and quaternion at the file boundary (a stored quat
  slightly off unit used to fail `tryMdhFromTransform`'s `|q|² ≈ 1` check).
- `DHTransformConverter` validates rotation AND translation: MDH needs `R(0,2)=0` and no residual of `t` along
  `(cosα, sinα)` in the yz plane; SDH needs `R(2,0)=0` and no residual along `(-sinθ, cosθ)` in xy.

## `PieperIKSolver` supported class (checked in the constructor; failing any means `isValid()==false`)

- Exactly 6 revolute joints with non-zero axes, given in axis/origin form. The constructor runs
  `detail::mdhChainFromDofs` (`src/robotics/core/src/kinematics/MdhChainConverter.hpp`) to build an equivalent
  MDH model from the physical joint axes (common-normal frames plus a z-screw gauge `S_i = Rz(φ_i)·Tz(δ_i)` on
  each link frame), carrying `mdh_base_` and `mdh_end_`. Consecutive coaxial joints leave only 5 effective
  degrees of freedom and are rejected. This is what lets URDF-style definitions (plain translations and
  arbitrary axes — e.g. the committed IRB fixture, axes z/y/y/x/y/x) use the analytic solver; before the
  conversion they fell back to `Iterative`.
- Structural checks on the converted MDH table (`mdh_[i]` of form `Rx(α)Tx(a)Rz(θ)Tz(d)`):
  - spherical wrist: `mdh_[4].a = mdh_[5].a = 0` and `mdh_[4].d = 0` (the three wrist axes meet at one point;
    `mdh_[3].a` only offsets that point along the arm's x axis and is carried as `wc_x`);
  - arm: `|sin(mdh_[1].alpha)| = 1` (tolerance `kEpsSin`), `sin(mdh_[2].alpha) = 0` (α = 0 or π),
    `mdh_[2].a ≠ 0`, `sin(mdh_[3].alpha) ≠ 0`, `mdh_[3].d ≠ 0`;
  - wrist twists: `sin(mdh_[4].alpha) ≠ 0` and `sin(mdh_[5].alpha) ≠ 0` (adjacent wrist axes parallel or
    anti-parallel leave the wrist with 2 DOF and the closed form under-determined).
- `solve()` converts the requested end pose into the MDH model frame (`mdh_base_.inverted() * target *
  mdh_end_.inverted()`), solves in total angles `w = θ₀ + q` (θ₀ = `theta_offset_`, the converted row's nominal θ;
  `mdh_[i].theta` stays 0) and reports `q = w - θ₀`. Values are canonicalized with `closestEquivalentInRange`
  to the same-configuration representative nearest the seed (and inside the bounds).
- `solve(target, solutions, seed)` sorts by 2π-wrapped distance from the seed. `setCheckJointLimits(false)`
  skips the limit filter (`equivalentInRange` also snaps a value within `kJointLimitTolerance` onto a bound).

At most 8 solutions (2 shoulder × 2 elbow × 2 wrist); unreachable / out-of-limit / FK-rejected branches
(position and rotation ≤ 1e-4) are dropped and 2π-equivalent duplicates are merged, so fewer may be returned.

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

## Current joint-state and solve contracts (2026-12-02, updated 2026-12-17)

- `DofInfo::isBounded()` is the one answer to "is this joint limited": `lower >= upper` (the default
  0/0 included) means unbounded. The IK solvers, `KinematicsBase::validateQ`, `MotionDevice::homeQ`
  and the XML loader all call it; a default `DofInfo` therefore accepts any IK value.
- `solveIK(pose, guess)` targets the **end frame**, not the last joint: `SerialKinematics` stores the
  fixed transform after the last joint (`end_tf_`) and strips it from the target. The explicit
  `(pose, end, base, state)` overload checks both frames against the chain's tree root (a base may be a
  sibling frame), strips the `end`→`chain_end_` offset, converts `base`→`common_base_`, then calls the
  same virtual; `end` may be the last joint or any descendant. Both entry points cannot drift.
- `guess` is seed 0 of the iterative solver (clamped into the bounds; a wrong-sized guess falls back to
  zero) and the ordering reference of the Pieper solver. `maxSeeds() == 0` means "no attempt" and
  `solve` returns false. The return contract is "zero, one or more solutions, not an exhaustive
  enumeration": the iterative solver stops at the first converging seed; Pieper enumerates the branches
  it validates.
- The bound setters (`KinematicsBase::setLowerBounds`/`setUpperBounds`) forward to the live solver
  (`IKSolver::setDofBounds`), and `SerialKinematics::setIKSolverType` reapplies the current bounds to the
  freshly created solver, so the chain's bounds and the solver's limits cannot drift apart.
- `State` holds one `QState` per frame tree, keyed by the tree root: any frame of the tree answers
  through that state, which is what `Joint::transform(state)` and `Device::getQ/setQ` rely on; two
  disjoint trees no longer share one joint vector. `QState::setup` registers only frames with non-empty
  `dofInfos()`.
- `Frame::addChild` rejects any ancestor (not only `this`): a parent cycle hangs every walk up the tree.
- `Joint::transform(const Q&)` throws `std::invalid_argument` when `q.size() != dofInfos().size()` (it used
  to silently return only the fixed transform); `Joint::transform(state)` reads the joint's Q from the state
  and goes through the same check.
- `MotionDevice` reads `lowerBounds()/upperBounds()/maxVelocityLimits()/maxAccelerationLimits()` from its
  `kinematics_` model (empty when the device is invalid); it no longer caches copies of the limits.
- `SerialKinematics::init`: fixed frames accumulate into `fixed_accum`; a moving frame's own
  `fixedTransform()` is folded into its FIRST dof's origin; later dofs of a multi-dof frame keep their own
  origins (they are relative to the previous dof's output frame, matching `Joint::transform`). `end_tf_`
  accumulates the fixed frames after the last moving frame.
- `JacobianIKSolver`: clears the output; seed 0 is the caller's guess clamped into bounds (wrong size → zero);
  random restarts draw bounded revolute in [lower, upper], unbounded revolute in [-π, π] and unbounded
  prismatic in ±100 mm (`kMaxLinearStep`). Convergence accepts only in-bounds values (snapping within
  `kJointLimitTolerance`); revolute iterates wrap across whole-turn boundaries via `equivalentInRange`, while
  prismatic joints clamp.
- `JointLimitUtils.hpp` (internal): `equivalentInRange` picks the in-range representative of a revolute angle
  (closest to zero) or snaps within tolerance; `clampIntoRange` wraps revolute joints and clamps prismatic
  ones; `closestEquivalentInRange` returns the representative nearest a reference inside the bounds.
- `XmlIOBase`: `parsePose` normalizes a stored quaternion, `parseJoint` normalizes the axis; prismatic
  limits follow the file unit, revolute limits stay radians; a one-sided limit warns and keeps the unbounded
  sentinel.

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
  `DeviceIOTest.LoadXmlFromFolder` pins the fallback for a two-joint chain; `DeviceIOTest.LoadsCommittedPackage` pins
  that the committed IRB fixture's recorded Pieper solver is actually valid in use (the axis/translation chain
  converts to MDH), and `RobotStudioTest.TheTeachingPanelSolvesThePoseItsRowsState` proves it solves.
- `SerialKinematics::init` folds a multi-dof frame's fixed transform into the first dof only; regression
  `SerialKinematicsTest.MultiDofJointFoldsFixedTransformIntoFirstDofOnly` (backlog `RS1` covers per-dof state for
  a planar joint beyond posing).

## Extra kinematics findings fixed in the 2026-12-17 round

- DH representability now checks the translation residual as well as the rotation column (see above);
  `UnrepresentableTest.MdhRejectsTranslationOffTheDPlane` / `SdhRejectsTranslationOffTheAPlane`.
- `PieperIKSolver` handles a non-zero nominal θ per joint and negative local z axes (`theta_offset_`; the axis is
  re-expressed as +z by the chain conversion), arbitrary input axes/origins through `MdhChainConverter.hpp`, and
  the `a3 ≠ 0` case (`PieperCompliantConfigurations.LinkParameterVariations` includes `a3=0.2`).
  `PieperRobotClass.AxisAndTranslationChainIsConvertedToMdh`, `ReorientedJointFramesDescribeTheSameRobot`,
  `JointAxisIsReadInTheJointsOwnFrame`, `SolutionValuesAreTheRepresentativesNearestTheSeed`,
  `CoaxialConsecutiveJointsAreRejected`.
- Boundary values: `addSolution` snaps to the bound when within `kJointLimitTolerance`, the Jacobian solver snaps
  its converged q to the bounds, and returned Pieper values are canonicalized to the representative nearest the
  seed (`closestEquivalentInRange`); `PieperRobotClass.ReturnedSolutionIsWithinTheStatedLimitAtTheBoundary`.
- Folded wrist (θ₅ = 0 / π with a non-canonical converged table): the singular branch selects the seed's w4, then
  walks the folded-wrist family (`w6 = ±w4 + c`) to where both joints fit the bounds.
  `PieperRobotClass.FoldedWristClampsSeedAndStillReproducesTheTarget`.
- `JacobianIKSolver` crossing a full-turn boundary continues via the equivalent angle instead of clamping at ±π
  (`JacobianFullTurnTest.CrossingAFullTurnBoundaryContinuesThroughTheEquivalentAngle`), clears a stale output on
  failure (`FailedSolveClearsTheCallerVector`), and uses unit-length axes from `IKSolver`'s constructor.
- The chain-to-MDH conversion is validated by `DHTransformConverter`'s extraction routines: each converted row
  goes through `tryMdhFromTransform`, so a non-MDH origin can no longer slip through as a "Pieper robot".

## Second-pass findings fixed on 2026-12-17

- `MotionDevice::init(nullptr)` / `Scanner::init(nullptr)` used to throw `no base link found`: the
  `asMotionData`/`asScannerData` wrap turned a null definition into an empty one that `initDevice()` rejected. A null
  definition now reaches `initDevice(nullptr)` unchanged, clearing the device
  (`WorkcellTest.InitWithANullDefinitionClearsTheDevice`).
- `KinematicsBase::getQ` advanced its write offset by the sub-vector it read (`jq.size()`), so a state set up on a
  middle frame (only that subtree registered) shifted later joints into earlier slots. `KinematicsBase::getQ` and
  `Device::getQ` now keep one slot per dof and read an absent joint as zero
  (`SerialKinematicsTest.GetQReadsAnAbsentJointAsZeroWithoutShiftingTheRest`,
  `WorkcellTest.GetQKeepsOneSlotPerDofWhenAJointIsAbsentFromTheState`).
- `Joint(FrameType)` pre-sized `DofInfo`s whose `type` stayed `RevoluteJoint` for a prismatic/planar frame; the
  constructor now seeds the motion types and axes its FrameType names (`WorkcellTest.JointDofInfosFromType`).
- `SerialKinematics::setIKSolverType` now syncs `ik_dofs_` bounds from the chain bounds before constructing the
  solver, so the chain model and the solver never disagree after a bound setter ran while no solver existed.
- Robotics IO: the `ctx.msgs` warning buffer was never read (each context dies with the call). Warnings are now
  emitted to the framework log (`VN_LOGW`) before the entry point returns; `WorkcellIO` also refuses to export an
  unnamed object (the parser already requires `<obj name>`), and an object mounted on an unnamed frame is still
  refused (`DeviceIOTest.ANonFatalLoadProblemReachesTheFrameworkLog`,
  `WorkcellIOTest.AnUnnamedObjectIsRefusedInsteadOfLost`).
- `Device::initDevice` resets `device_kind_` to the subclass default (`default_device_kind_`, set by
  `setDeviceKind`) before applying a definition's named kind, so a re-init with `kind == Other` restores the
  subclass default (`WorkcellTest.ReinitRestoresTheSubclassDefaultKind`).
