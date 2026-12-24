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
- The shared finite/unit-quaternion pose check is `detail::isValidPose` in the private
  `src/robotics/core/src/kinematics/PoseValidation.hpp` (`kUnitQuaternionTolerance = 1e-6`), used by `IKSolver`
  construction and both solvers. `IKSolver`'s protected constructor body lives in `IKSolver.cpp`, not the SDK
  header.

## `PieperIKSolver` supported class (checked in the constructor; failing any means `isValid()==false`)

- Exactly 6 revolute joints with non-zero axes, given in axis/origin form. The constructor runs
  `detail::mdhChainFromDofs` (`src/robotics/core/src/kinematics/MdhChainConverter.hpp`) to build an equivalent
  MDH model from the physical joint axes (common-normal frames plus a z-screw gauge `S_i = Rz(φ_i)·Tz(δ_i)` on
  each link frame), carrying `mdh_base_` and `mdh_end_`. Consecutive coaxial joints leave only 5 effective
  degrees of freedom and are rejected. This is what lets URDF-style definitions (plain translations and
  arbitrary axes — e.g. the committed IRB fixture, axes z/y/y/x/y/x) use the analytic solver; before the
  conversion they fell back to `Iterative`.
- Structural checks on the converted MDH table (`mdh_[i]` of form `Rx(α)Tx(a)Rz(θ)Tz(d)`):
  - spherical wrist: `mdh_[4].a = mdh_[4].d = mdh_[5].a = 0` (the three wrist axes meet at one point);
  - wrist twists: `sin(mdh_[4].alpha) ≠ 0` and `sin(mdh_[5].alpha) ≠ 0` (adjacent wrist axes parallel or
    anti-parallel leave the wrist with 2 DOF and the closed form under-determined);
  - arm positioning rank: `makeThreeAxisArmModel` / `hasFullArmPositioningRank` in
    `src/robotics/core/src/kinematics/ThreeAxisArmSolver.hpp` reject only structural loss of a positioning DOF:
    `rho3Sq = mdh_[3].a² + (mdh_[3].d·sin(mdh_[3].alpha))² = 0` (wrist centre on the joint-3 axis), all three arm
    axes parallel (`sin(mdh_[1].alpha) = sin(mdh_[2].alpha) = 0`), coaxial arm pairs (`sin(mdh_[k].alpha) = 0`
    with lateral `mdh_[k].a = 0`), and all three arm axes concurrent at the base origin
    (`mdh_[1].a = mdh_[1].d = mdh_[2].a = 0`, which confines the wrist centre to a sphere). No planar/PUMA
    restrictions remain; arbitrary arm twists/offsets are valid, e.g. `alpha2 = 90°`, `alpha1` non-90°,
    `a2 = 0` with skew axes, and `alpha3 = 0` or `mdh_[3].d = 0` with `mdh_[3].a ≠ 0`.
- `solve()` converts the requested end pose into the MDH model frame (`mdh_base_.inverted() * target *
  mdh_end_.inverted()`), solves in total angles `w = θ₀ + q` (θ₀ = `theta_offset_`, the converted row's nominal θ;
  `mdh_[i].theta` stays 0) and reports `q = w - θ₀`. Values are canonicalized with `closestEquivalentInRange`
  to the same-configuration representative nearest the seed (and inside the bounds).
- `solve(target, solutions, seed)` sorts by 2π-wrapped distance from the seed. `setCheckJointLimits(false)`
  skips the limit filter (`equivalentInRange` also snaps a value within `kJointLimitTolerance` onto a bound).

At most 8 solutions (up to 4 arm configurations × up to 2 wrist branches); unreachable / out-of-limit /
FK-rejected branches (position and rotation ≤ 1e-4) are dropped and 2π-equivalent duplicates are merged, so fewer
may be returned. Near-singular arm candidates within `kArmAngleTol = 1e-4` rad are merged keeping the smaller
wrist-centre residual. The shoulder singularity (target wrist-centre radius ≤ `kArmGeomTol` × geometry scale)
uses the in-bounds seed-nearest representative passed from `PieperIKSolver` as `preferred_shoulder_w0` instead of
hardcoding 0. Arm line/circle tolerances scale with the robot's link length (`length_scale`), so a uniformly scaled
robot keeps the same branch set and the at-most-eight count. Final verification evaluates the physical
axis/origin chain against the requested target with nominal θ kept separate from `q`; `addSolution` similarly
checks the separated MDH chain, so a huge seed/canonical angle cannot absorb `theta_offset_` in double rounding.
Near-folded wrists (|cos θ₅| ≈ 1) recover |sin θ₅| from `R(0,2)² + R(1,2)² = P² + Qw²`; the regular/singular
threshold is `kWristRegularTol = 1e-20`.

## Derivation anchors that must not be changed casually

- Wrist decomposition `R_wrist = Rx(−α₃)·R₀₃ᵀ·R_target = Rz(θ₄)Rx(α₄)Rz(θ₅)Rx(α₅)Rz(θ₆)`;
  `c₅ = (cα₄cα₅ − R_wrist(2,2))/(sα₄sα₅)`.
- Arm position `v(w1,w2) = t1 + R1(w1)·(t2 + R2(w2)·t3)` in the frame before the row-0 `Rz(w0)`; row-0 has
  `alpha = a = 0` after conversion and `p_w_des = T0_fixed⁻¹·(tool − d₆z)` already includes `Tz(d1)`. The solver
  solves in total angles `w = θ₀ + q`, with row 3's translation `t3 = (a3, −d3·sinα3, d3·cosα3)`.
- General 3R reduction (`ThreeAxisArmSolver.hpp`): joint 1 only rotates `v` about z, so `v_z = p_w.z` and
  `|v|² = |p_w|²` eliminate `w0`. With `q = c2·a3 − s2·(−d3 sinα3)`, `u = s2·a3 + c2·(−d3 sinα3)` (circle
  `q² + u² = rho3Sq`), `W_x = a2 + q`, `W_y = −sa2·d23 + ca2·u`, `W_z = ca2·d23 + sa2·u` (`d23 = d2 + d3·cosα3`),
  both constraints are linear in `(q, u)` for fixed `w1` (the `ArmAffineSystem` coefficients in the header are the
  single source for both the degree-≤8 elimination polynomial and evaluation). Root isolation runs on two bounded
  tangent charts (`tan(w1/2)` and `tan((w1−π)/2)`, both `|t| ≤ 1`); each root intersects its better-conditioned
  linear row with the circle, filters by the other row, recovers `w2` from `(q,u)`, then `w0` from horizontal
  alignment. Do not divide by the 2×2 determinant: singular arm configurations have dependent rows and must keep
  both line/circle branches.
- `pw_test` inside `tryArmConfiguration` must live in the **same frame** as `p_w_des`:
  `pw_test = T0_inv·(T0T1T2·p_w4)`.
- The constructor defaults `is_valid_` to false, validates after conversion, and `solve()` keeps the
  `dofs().size() == 6` guard. The spherical-wrist check includes `mdh_[4].d = 0` (`d5`), not only the `a` terms.

## Verification recipe (must run when this module changes)

- **Random FK→IK round trip**: check "the generating solution comes back + every solution's FK
  reproduces the target + the count is ≤ 8".
- **General twist/link random matrix** (`PieperGeneralArm.RandomTwistAndLinkRoundTrip`): 40 random spherical-wrist
  robots with random arm twists, links, base offsets and non-parallel wrist twists × 20 poses; also
  `PieperRobotClass.GeneralThreeAxisArmGeometryIsSupported` pins α₁ non-90°, α₂ = 90°, a₂ = 0 with skew axes,
  α₃ = 0 with a₃ ≠ 0, and d₄ = 0 with a₃ ≠ 0.
- **Singular/scaled/seed regressions**: `PieperGeneralArm.ShoulderSingularityRespectsJointOneBounds` (bounded q0
  excludes 0), `HugeSeedFoldedWristStaysPhysicallySound` (1e20/1e300 seed), `ScaledRobotKeepsAtMostEightSolutions`
  (0.1× robot ≤8), `NearFoldedWristSweepRecoversTheConfiguration` (θ₅ from 1e-8 to 1e-3), and
  `ThreeAxisArmSolverInternalTest.RootsOutsideIntervalAreNotClampedIntoIt`.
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
- **Bounds, extreme seed and non-finite inputs** (`PieperGeneralArm.BoundsExtremeSeedAndNonFiniteInputsStayFailClosed`
  and existing `PieperRobotClass` cases): finite 1e300 seeds stay sound and canonicalized; NaN/Inf target, seed or
  bounds fail closed and clear `solutions`; returned solutions stay inside shifted general bounds.
- Mutation counter-check: reintroduce `|sin(mdh_[1].alpha)| = 1` and `GeneralThreeAxisArmGeometryIsSupported` goes
  red; drop `hasFullArmPositioningRank` and `UnsupportedRobotsAreRejected` goes red; bypass the final FK check and
  the soundness assertions fail.

## Iterative-interface knobs (borrowed from RobWork's `invkin`, 2026-09-27)

- `IKSolver::setCheckJointLimits(bool)` / `isCheckingJointLimits()` (default true): an explicit switch.
  With it off, `PieperIKSolver` no longer rejects out-of-limit solutions and no longer wraps by 2π (it
  returns the raw solution, still passing the FK gate); with it off, `JacobianIKSolver` also stops clamping
  intermediate iterates (the clamp knob only applies while checking is enabled), so outside-bound targets are
  reachable with this switch alone. With checking enabled and `setClampToBounds(false)`, free iterates may cross
  a full-turn boundary and `snapToJointLimits()` maps a converged revolute value to its equivalent in-bounds
  representative before validation. `setConstraintMask` all-false fails closed (returns false/empty).
- `IterativeIKSolver`'s `maxError()` (default 1e-6, the tolerance of **each enabled task component**, not
  a norm), `maxIterations()` (150), `maxSeeds()` (8), `isClampToBounds()` (true), `constraintMask()`
  (all true). The defaults equal the old hard-coded values, so behaviour is unchanged.
- `constraintMask()` mirrors RobWork's `Target::enabled[6]`: 0-2 = x/y/z, 3-5 = rotation-vector
  components; a disabled component is zeroed in both the error vector and the Jacobian columns ⇒ IK "on
  position only" or "on orientation only" is supported.
- `KinematicsBase::ikSolver()` gained a non-const overload so these knobs can be turned through the
  workcell path.
- Not ported (deliberately): the `IKMetaSolver` / `AmbiguityResolver` layering, via-point interpolation
  and `JacobianSolverType`. General first-three-joint geometry (`|sinα₁|≠1` included) is covered by our own
  polynomial-elimination arm solver in `ThreeAxisArmSolver.hpp`, not copied from RobWork.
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
  freshly created solver. Direct `ikSolver()->setDofBounds()` changes are synced back into
  `KinematicsBase`'s bounds on access/validation and before solver recreation (`syncBoundsFromSolver`), so the
  chain's bounds and the solver's limits cannot drift apart. The explicit-frame `solveIK(pose,end,base,state)`
  rejects a base frame whose pose is moved by the chain's joints (converting with its frozen state pose would
  return an infeasible q); ancestor/sibling/fixed-prefix bases remain valid.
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
  `kJointLimitTolerance`) when checking is enabled; revolute iterates wrap across whole-turn boundaries via
  `equivalentInRange`, while prismatic joints clamp; converged free iterates are wrapped through
  `closestEquivalentInRange` before the bound check. All-false `constraintMask` fails closed.
- `JointLimitUtils.hpp` (internal): `equivalentInRange` picks the in-range representative of a revolute angle
  (closest to zero) or snaps within tolerance; `clampIntoRange` wraps revolute joints and clamps prismatic
  ones; `closestEquivalentInRange` returns the representative nearest a reference inside the bounds and uses
  the same relaxed bound-snap range as `equivalentInRange` when no strict lattice point fits. Large finite
  angles reduce through libm `sin`/`cos` + `atan2` (avoiding double-2π phase drift) and candidates are verified
  on the unit circle; an unrepresentable huge-bound candidate fails closed/returns the raw value unchanged.
- `XmlIOBase`: `parsePose` normalizes a stored quaternion, `parseJoint` normalizes the axis; prismatic
  limits follow the file unit, revolute limits stay radians; a one-sided limit warns and keeps the unbounded
  sentinel.

## Post-P1 robustness contracts

- `DHTransformConverter`: `isMdhRepresentable` / `isSdhRepresentable` and `try*FromTransform` share one finite
  isometry check: finite translation, unit quaternion within the supplied tolerance, finite non-negative
  tolerance, then the rotation/translation residual checks. NaN/Inf and zero/non-unit quaternions fail closed.
- `MdhChainConverter.hpp`: for a near-parallel consecutive pair (small but nonzero common-normal radius) the
  lateral-offset gauge is used only when its MDH residual fits `kMdhTol`; otherwise the exact common-normal gauge
  is tried, removing the discontinuity at `kParallelTol`. Axis normalization uses scale-safe `length()`
  (`Math.hpp safeLength`), so finite extreme axes (`1e200` / `1e-200`) normalize correctly in `Joint::transform`,
  `IKSolver` and the converter. `Vector3::normalize` similarly scales by the largest component.
- `KinematicsBase` explicit `solveIK` accepts only bases whose pose is fixed under the chain's joints; a base
  equal to or below a chain joint returns empty. `KinematicsBase::lowerBounds()/upperBounds()/validateQ()` sync
  from the live solver (mutable copies) and `setIKSolverType` preserves direct `setDofBounds` updates.
- `JacobianIKSolver` clamps intermediate iterates only when both `isClampToBounds()` and
  `isCheckingJointLimits()` are true; converged revolute iterates outside a box wrap to the equivalent in-bound
  value; all-disabled masks fail closed. Tests: `JacobianLimitEdgeTest.*`, `JacobianMaskEdgeTest.*`,
  `SerialKinematicsTest.ExplicitFrameOverloadRejectsAMovingBaseFrame`,
  `KinematicsValidationTest.DirectSolverBoundsPropagateAndSurviveRecreation`.
- `Math.hpp safeLength` scales by the largest component for floating point; `normalizeAngle` /
  `normalizeAnglePositive` use libm `sin`/`cos` + `atan2` above `1e6` rad to preserve fractional turns for
  huge finite inputs. Tests: `MathTest.NormalizeAnglePreservesHugeAngleDirections`,
  `MathTest.VectorLengthAndNormalizationAreScaleSafe`, `JointLimitUtilsTest.*` huge-angle/huge-bound cases.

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
