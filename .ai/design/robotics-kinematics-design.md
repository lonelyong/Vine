# Robotics kinematics — frame tree, chain model and IK solvers

> **Status**: current
> **Last verified**: 2026-12-24
> **Scope**: the `vn::robotics::kinematics` module: the frame tree and joint state, the axis/origin joint contract, the serial-chain model, the modified-DH converter, the analytic (Pieper) and iterative (damped least-squares Jacobian) IK solvers, joint-limit handling, and solver selection. Workcell object ownership (`robotics-io-design.md`), proximity (`robotics-proximity-design.md`) and the Robot Studio teaching panel (`robotstudio.md`) are out of scope.
> **Sources**: `src/robotics/core/sdk/vine/robotics/kinematics/*.hpp`, `src/robotics/core/src/kinematics/*.cpp`, `src/robotics/core/src/kinematics/MdhChainConverter.hpp`, `src/robotics/core/src/kinematics/ThreeAxisArmSolver.hpp`, `src/robotics/core/src/kinematics/JointLimitUtils.hpp`, `src/robotics/core/src/kinematics/PoseValidation.hpp`, `tests/test_robotics_core/*`, `tests/test_robotics_io/DeviceIOTest.cpp`.
> **Backlog**: `../backlog/robotics-kinematics.md`, `../backlog/robotstudio.md` (`RS1`); multi-chain kinematics is noted under `RS11` in `robotstudio.md`.

## 1. Overview

### 1.1 Problem and background

The robotics core poses a scene's frame tree and solves inverse kinematics for device definitions. A definition stores each joint the URDF way — a fixed transform from the parent link frame plus a local motion axis — while classical analytic IK (Pieper's spherical-wrist decoupling) is derived in a modified Denavit-Hartenberg (MDH) table. Those two descriptions differ: a URDF-style joint origin is a general isometry, not an MDH row. The module therefore has three separate jobs:

- the **frame tree and state** (`Frame`, `QState`, `State`): where a joint value lives and how a frame's transform composes from its ancestors;
- the **chain model** (`SerialKinematics`): turning a base-to-end frame path into a linear list of degrees of freedom with effective origins and an end offset;
- the **inverse-kinematics solvers** (`IKSolver`, `PieperIKSolver`, `JacobianIKSolver`): inverting a target pose, with one contract and one type-selected instance.

Reference implementations keep the same split: RobWork's `invkin` package separates the solver interface (`InvKinSolver`), the analytic `PieperSolver`, the numeric `JacobianIKSolver` and the orchestration layer; Orocos KDL separates `ChainFkSolverPos`, `ChainIkSolverPos_LMA` and `ChainIkSolverPos_NR_JL`; Corke's Robotics Toolbox separates the serial-link model from `ikine6s` and the numerical `ikine` solvers. Vine keeps the model and the solver contracts, and deliberately leaves the orchestration layer out (see `G8` in §7).

### 1.2 Goals

- One physical joint model, `DofInfo` (type, origin, unit axis, variable's own unit bounds, dynamic limits) that `Joint::transform()` and the IK solvers read the same way.
- Forward kinematics for any serial chain; an exact analytic IK for 6-DOF revolute robots with a spherical wrist, regardless of how the joint axes and origins are stored; a damped least-squares iterative IK for general DOF counts and target masks.
- Joint-limit behaviour with one boundedness rule (`DofInfo::isBounded`), whole-turn equivalence at boundary crossings, and returned solutions that respect the stated bounds.
- One solver contract (`IKSolver::solve(target, solutions[, seed])`), one solver instance per chain chosen by `IKSolverType`, and no hidden global state.

### 1.3 Non-goals

- No trajectories, velocity/acceleration integration, dynamics or collision detection (proximity is its own interface layer).
- No closed-form inverse kinematics beyond the six-revolute spherical-wrist class (no general 6R polynomial solver, no redundancy resolution / null-space secondary tasks). Inside that class the first three joints use the general 3R position subproblem, not only planar or PUMA layouts.
- No true Levenberg-Marquardt acceptance test or singularity classification; the iterative solver uses the damped least-squares form with a light adaptive damping rule.
- No solver registry, caller-supplied solver instance or meta-solver layering (RobWork's `IKMetaSolver` / `AmbiguityResolver`); the chain owns the one instance its type selects.
- No multi-chain or multi-end kinematics: `MotionDevice` builds one `SerialKinematics` from the base to the first end frame.

### 1.4 One-paragraph conclusion

**A joint is an axis plus an origin; `SerialKinematics` flattens a base-to-end path into one list of degrees of freedom; `PieperIKSolver` converts the physical joint axes to an equivalent MDH model, solves the general 3R arm position and spherical-wrist branches, `JacobianIKSolver` runs damped least squares on the geometric Jacobian, and both share one joint-limit vocabulary (`DofInfo::isBounded`, whole-turn equivalence, seed-nearest representative) and one solver-selection rule (`IKSolverType` → one owned instance).**

## 2. Design Points

### 2.1 The joint's physical description is an axis in its own input frame plus an origin

- **What**: `DofInfo` holds `type` (`RevoluteJoint` / `PrismaticJoint`), `origin` (the fixed transform from the parent frame to this dof's input frame), `axis` (unit vector in that input frame), variable-unit bounds (`lower`/`upper`, with `isBounded()`), and optional velocity/acceleration limits. `Joint::transform(q)` composes `fixedTransform · (origin₀ · motion₀) · (origin₁ · motion₁) …`, and a revolute motion is `Rot(axis, q)`, a prismatic one `Translate(axis·q)`. A joint frame whose `dofInfos()` is empty is a fixed frame.
- **Why**: This is the vocabulary a device definition and URDF use (`G1`, `G4`, `G12`), and it keeps the moving axis in the frame where it is applied — no implicit re-indexing through a DH table. Normalising the axis once at the boundary (IKSolver constructor, XML parser, and a defensive normalise for prismatic translation in `Joint::transform`) keeps every solver agreeing on one unit direction.
- **Boundary**: `DofInfo` is identity and motion semantics, not a kinematic model; the solver chain (`SerialKinematics`) is the one place that folds fixed frames into effective origins (`G13`, `G14`).

### 2.2 The frame tree and the state are separate lifetimes

- **What**: `Frame` is a parent/child tree node with a `fixedTransform()` and virtual `transform(state)`. `State` keeps one `QState` per frame-tree root, and `State::qstate(frame)` answers through the root of the frame's tree; `QState` packs the joints of one tree into one flat `Q` (SmallVector inline for the common small chains) and maps each registered frame to a sub-range. `QState::setup(root)` registers every frame whose `dofInfos()` is non-empty and zero-fills the values.
- **Why**: Joint values belong to a session/view state, not to the definition (`G14`): a device definition (`.rsdev`) stores no joint pose, while a scene (`.rscell`) does. Keying by tree root lets any frame of a tree answer its state and keeps two disjoint trees from sharing one vector (`G1`).
- **Boundary**: `Frame` and the state are not thread-safe; the tree owns no frames (non-owning `rptr`), so the owner (`Device` / `Workcell`) must outlive the state and any solver borrowing its frames (`G10`). `Frame::addChild` rejects null, already-parented, self and any ancestor, so no walk up the tree can cycle.

### 2.3 `SerialKinematics` linearises the chain once at construction

- **What**: `SerialKinematics(base, end)` walks the frame path from `end` up to `base` (excluding `base`), collects every frame with a non-empty `dofInfos()` as a joint, accumulates fixed-frame transforms into `fixed_accum`, and builds `ik_dofs_` (effective `DofInfo`s for the solvers). A moving frame's own `fixedTransform()` belongs to its FIRST dof's origin; later dofs of a multi-dof frame keep their relative origins because `Joint::transform` composes them in sequence. Fixed frames after the last joint become `end_tf_` (the target is the end frame, not the last joint output).
- **Why**: One translation from the frame tree to a flat chain serves forward kinematics, both IK solvers, bounds and summaries (`G3`, `G5`). The chain also records per-dof types and limits and sets up the `QState` shape, so a caller never repeats the walk.
- **Boundary**: The chain is a view of the frames at construction; rebuilding after a definition change is `Device::init`'s job. `solveIK(pose, guess)` expects the pose of the chain's END frame in the chain base and strips `end_tf_` before calling the solver. The explicit-frame overload accepts a `base` in the same tree only when its pose relative the chain base is fixed under the chain's joints (ancestor, sibling branch or fixed prefix); a base moved by the chain is rejected empty because converting the target with its current state pose would freeze a frame that the solution then moves.

### 2.4 One solver contract, one type-selected instance

- **What**: `IKSolver` declares `solve(target, solutions)`, `solve(target, solutions, seed)`, `dofs()`, `isValid()`, `setCheckJointLimits()`, and `setDofBounds(index, lower, upper)`. Its protected constructor is declared in the SDK header and defined in `IKSolver.cpp`; the shared finite/unit-quaternion target check is the private `PoseValidation.hpp` helper `detail::isValidPose`. `ClosedFormIKSolver` and `IterativeIKSolver` are thin bases (the latter carries the tuning knobs: `maxError`, `maxIterations`, `maxSeeds`, `isClampToBounds`, `constraintMask`). `KinematicsBase` owns one `std::unique_ptr<IKSolver>`; `setIKSolverType(type)` replaces it to match the reported type, and `SerialKinematics::setIKSolverType` constructs the matching concrete solver from `ik_dofs_` (after syncing the current chain bounds into it). `KinematicsBase` also syncs bounds back from a live solver before bound access/validation and solver recreation, so a direct `ikSolver()->setDofBounds()` update is visible through the chain and survives `setIKSolverType`.
- **Why**: A solver instance is a strategy of the chain, not a second source of truth for "which solver runs" (`G4`, `G8`): a type enum plus a factory, with the instance always matching the reported type. `setIKSolverType(None)` leaves a null instance rather than a stale one.
- **Boundary**: Callers tune tolerances, iteration budgets, seeds and mask through `ikSolver()`; they never inject a foreign solver object. The return contract is "zero, one or more feasible solutions, not an exhaustive enumeration" — the iterative solver stops at the first converging seed, Pieper enumerates all validated branches.

### 2.5 The analytic solver converts the chain to an equivalent MDH model

- **What**: `detail::mdhChainFromDofs` (`MdhChainConverter.hpp`) takes six revolute `DofInfo`s in axis/origin form and produces an equivalent MDH table plus `base` and `end` transforms. It first re-expresses each joint rotation as about +z (`Rot(axisᵢ, q) = Rᵢ·Rot_z(q)·Rᵢ⁻¹`, `Rᵢ·e_z = axisᵢ`, same q), then assigns a z-screw gauge `Sᵢ = Rz(φᵢ)·Tz(δᵢ)` to each link frame so `Sᵢ₋₁⁻¹·O'ᵢ·Sᵢ` is an MDH row (`φ` picks the common-normal x axis; `δ` zeroes the translation residual). Each row is extracted with `tryMdhFromTransform`. Parallel axes use the lateral offset as the common normal; two coaxial consecutive joints leave only five effective DOF and are rejected. `PieperIKSolver` then validates the geometric class on the converted table — spherical wrist, non-parallel wrist twists, and full three-dimensional wrist-centre positioning rank of joints 1-3 — stores the nominal row angles in `theta_offset_` (reporting `q = w − θ₀`), and converts the requested pose into the MDH frame (`mdh_base_⁻¹ · target · mdh_end_⁻¹`). The arm position subproblem is solved analytically by `ThreeAxisArmSolver.hpp` for arbitrary twists and link offsets: the position constraints are linear in the row-3 circle coordinates `(q, u)` for fixed `w₁`, eliminating them gives a bounded trigonometric polynomial root-isolation problem, each root recovers `w₂` from its line/circle intersection, and the horizontal alignment gives `w₀`. `PieperIKSolver` then enumerates the wrist branches (up to two per arm configuration), rejects branches that violate limits or fail its internal FK check, merges 2π-equivalent duplicates and orders by wrapped distance from the seed. Near-folded wrists use the off-diagonal entries to recover the small wrist angle instead of rounding `cos θ₅` to ±1, and final verification compares the physical axis/origin chain with the requested target so a huge canonicalized angle cannot pass with a folded nominal offset that lost its low bits.
- **Why**: It decouples "how a robot is stored" from "which closed form applies" (`G1`, `G9`). A real device definition (the committed IRB package: axes z/y/y/x/y/x with plain link translations) is a valid Pieper robot; before the conversion the solver rejected it and the loader fell back to the iterative solver. The conversion also makes a negative local z axis and a nominal θ offset ordinary cases instead of special branches.
- **Boundary**: Analytic support still stops at the spherical-wrist class checked on the converted table (the class is validated, not assumed); the conversion and the 3R position derivation are internal details of `PieperIKSolver` (no public MDH parser or subproblem API). Structural arm rank losses are rejected explicitly instead of keeping one derivation's parameter restrictions; the shoulder singularity uses the in-bounds seed-nearest representative for the unobservable joint-1 angle, and the folded-wrist singular branch (θ₅ = 0 or π) walks the one-parameter `(w₄, w₆)` family to where both joints fit if the seed's partner does not.

### 2.6 The iterative solver is geometric-Jacobian damped least squares

- **What**: `JacobianIKSolver::solveFromSeed` computes FK and the geometric Jacobian at the current `q`: revolute column `Jv = zᵢ × (p_ee − pᵢ)`, `Jw = zᵢ`; prismatic column `Jv = zᵢ`, `Jw = 0`. Per iteration it forms the 6×6 task error (orientation error is the SO(3) log map `2·atan2(|v|, w)·v/|v|` of `q_target·q_current⁻¹`), solves `(J Jᵀ + λ²I)·y = e`, sets `Δq = Jᵀ·y` (the damped least-squares step, valid for n < 6, n = 6 and n > 6), limits the per-joint step (`0.5 rad` / `100 mm` in the in-memory unit), and adapts λ (`0.7×` on error decrease, `2×` on increase, clamped to `[1e-4, 10]`). Seed 0 is the caller's guess (clamped into bounds; wrong size falls back to zero); further seeds are uniform in the bounds (bounded revolute), `[-π, π]` (unbounded revolute) or `±100 mm` (unbounded prismatic). Convergence checks each enabled `constraintMask` component against `maxError()`.
- **Why**: It handles any DOF count and a partial task (position-only / orientation-only) with one mechanism, matching the geometric Jacobian conventions of Line 2.1 and the KDL DLS form (`G4`, `G10`). The seeds are deterministic (MT19937 seed 42), so a solve is repeatable.
- **Boundary**: Step clamping applies only while `isCheckingJointLimits()` is true; disabling limit checking alone allows outside-bound solutions (matching the shared interface), while `setClampToBounds(false)` with checking enabled leaves iterates free and canonicalizes a converged revolute value to its equivalent in-bounds representative before validation. An all-false `constraintMask` fails closed with an empty result instead of reporting the seed. The solver returns at most one solution and clears `solutions` when it fails; `maxSeeds() == 0` attempts nothing.

### 2.7 One joint-limit rule and a whole-turn equivalence

- **What**: `DofInfo::isBounded()` is the single answer to "is this joint limited": `lower >= upper` (including the default 0/0) means unbounded. `JointLimitUtils.hpp` holds the shared helpers: `equivalentInRange` returns an in-range representative of a revolute angle (choosing the one closest to zero) or snaps a value within `kJointLimitTolerance` onto the bound; `clampIntoRange` wraps revolute joints and clamps prismatic ones; `closestEquivalentInRange` selects the same-configuration representative nearest a reference inside the bounds, including the same bound-snap tolerance when no strict representative fits. Large finite angles reduce through the C library's `sin`/`cos` to avoid double-2π phase drift, and a candidate whose unit-circle equivalence cannot be guaranteed is rejected/left unchanged (fail-closed). `KinematicsBase::setLowerBounds`/`setUpperBounds` forward to the live solver via `setDofBounds`; direct solver bound updates sync back into the chain bounds and `SerialKinematics::setIKSolverType` copies the current chain bounds into `ik_dofs_` when it recreates the solver; `validateQ` and the solvers read the same range.
- **Why**: Two answers to "is this angle in range" (a strict check in one place, a tolerance in another) produce messages like "IK returned a solution, `setQ` throws" (`G1`, `G4`). One boundedness rule and one 2π helper keep the solver, the validator and the device's home configuration consistent.
- **Boundary**: The helpers are internal to the module; the public contract states the bounds in the variable's own unit, and the solver returns values inside them when checking is enabled. With `setCheckJointLimits(false)` values outside the limit are allowed (and `closestEquivalentInRange` leaves an unfixable value unchanged); the iterative solver's intermediate clamping follows the same limit-checking switch.

### 2.8 Units and the file boundary

- **What**: A revolute variable and its bounds are in radians and never scaled. A prismatic variable, its bounds, velocity and acceleration limits are lengths in the in-memory unit (millimetres by default) and the XML loader scales them by the file's `len_unit_scaling`. The iterative solver's per-iteration step clamp (100 mm) and prismatic random-seed range use that same unit. At the file boundary, `XmlIOBase::parsePose` normalises the stored quaternion and `parseJoint` normalises the stored axis; `tryMdhFromTransform` requires a unit quaternion (`|q|² ≈ 1`), so this prevents an authoring-tool rounding drift from rejecting a device.
- **Why**: The solver works in the model's own units rather than converting or mixing metres and millimetres (`G4`, `G6`). Normalising at the boundary is one home for the data-quality fix instead of guarding in every consumer (`G1`, `G7`).

### 2.9 Ownership and lifetime stay with the caller

- **What**: `Frame` parent/child links, `SerialKinematics::joints()`, `IKSolver::dofs()` and `QState`/`State` keys are non-owning references/pointers to frames owned by the `Device`/`Workcell`. `Q` owns its values (SmallVector with inline capacity 8); `IKSolver` returns solutions by value. `PieperIKSolver` keeps only value copies (MDH table, base/end transforms, offsets).
- **Why**: A solver or state that shared ownership of frames would create cycles and hide the device's teardown order (`G10`, `G14`). The owner (`Device::init` / `Workcell`) rebuilds the state and the chain when the frame tree changes, which is when the pointers may change.
- **Boundary**: A `State` or solver must not outlive the frames it borrows; `MotionDevice::init` rebuilds its kinematics and state; `Device::init` re-parents mounted objects off old joint frames before releasing them.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Frame tree and FK | Parent/child tree; `frameInWorld`/`frameInFrame`; cycle rejection in `addChild`/`removeChild` | landed |
| F2 | Joint state | `QState` per tree root; flat `Q` sub-ranges; `State::qstate(frame)`; `setup`/`copyFrom` | landed |
| F3 | Serial chain model | `SerialKinematics` flattens a base–end path into `ik_dofs_`, `joints_`, `end_tf_`, limits and solver | landed |
| F4 | Solver interface and selection | `IKSolver` contract, `IKSolverType`, `KinematicsBase` bounds/validation/state helpers | landed |
| F5 | Analytic Pieper IK | MDH conversion + general 3R arm position + spherical-wrist closed form, seed ordering, folded-wrist handling | landed |
| F6 | Iterative Jacobian IK | Damped least squares, constraint mask, deterministic seeds, limit handling | landed |
| F7 | Joint limits and equivalences | `isBounded`, 2π representatives, seed-nearest output, bound propagation | landed |
| F8 | DH transform conversion | MDH/SDH forward transforms, representability checks (rotation + translation), extraction | landed |

### 3.1.1 F1 Frame tree and forward kinematics

- **Behaviour**: A `Frame` has an optional parent, children, a `fixedTransform()` and a virtual `transform(state)`. `Frame::frameInWorld(frame, state)` composes the root-to-frame chain; `frameInFrame(from, to, state)` requires the same tree root and returns `frameInWorld(to)⁻¹ · frameInWorld(from)`. `DofInfo`s are read from `dofInfos()` (empty for fixed frames); `Frame::dof()` reflects the frame type's nominal count (`Fixed` 0, `Revolute`/`Prismatic` 1, `Planar` 3). `Joint(FrameType)` seeds its `DofInfo`s with the motion types and axes that type names (`Prismatic` = x, `Revolute` = z, `Planar` = x/y/θ), so a constructed joint's frame type and its dof list start in agreement.
- **Constraints** (C4): frames are non-owning references; the tree must be mutated only from the owning thread; `addChild` rejects a null, parented, self or ancestor child.
- **Requirements** (R1): `frameInFrame` throws `std::invalid_argument` for a null frame or two different roots; `frameInWorld` throws for a null frame.
- **Acceptance** (T1): `FrameTest.*`, `SerialKinematicsTest.AJointsOwnFixedTransformIsPartOfItsOrigin`, `WorkcellTest.JointDofInfosFromType`.
- **Caveats** (N1): `Frame::dof()` is type-derived while the live count is `dofInfos().size()`; the constructor seeds the list from the type, but a later `Joint::setDofInfos` that disagrees with the frame type still leaves the two answers apart (the solver uses `dofInfos().size()`).

### 3.1.2 F2 Joint state

- **Behaviour**: `QState::setup(root)` walks the tree, registers every frame with a non-empty `dofInfos()` at a flat offset, zero-fills the vector; `getQ(joint)` returns a sub-vector (empty for an unregistered frame); `setQ(joint, q)` validates the joint is registered and the size matches; `copyFrom(other)` copies shared frames by pointer. `State::setup(frame)` stores the state under that tree's root; `State::qstate(frame)` looks up by root and creates on the non-const path.
- **Constraints** (C4): not thread-safe; state references frames without owning them.
- **Requirements** (R2): `State` keys by tree root, so a workcell state set up on the world frame serves every device in it; `qstate` const returns an empty `QState` for an un-set-up tree.
- **Acceptance** (T2): `QStateTest.*`, `WorkcellTest.DeviceGetSetQ`, `SerialKinematicsTest.GetSetQ`,
  `SerialKinematicsTest.GetQReadsAnAbsentJointAsZeroWithoutShiftingTheRest`,
  `WorkcellTest.GetQKeepsOneSlotPerDofWhenAJointIsAbsentFromTheState`.
- **Caveats** (N2): reading a joint that was never registered returns an empty `Q`; `KinematicsBase::getQ` and
  `Device::getQ` keep one slot per dof and read an absent joint as zero, so an un-set-up or middle-frame-set-up
  state never shifts the joints after it.

### 3.1.3 F3 Serial chain model

- **Behaviour**: `SerialKinematics(base, end)` checks both frames, walks from `end` to `base` (throwing if `end` is not a descendant), accumulates `fixed_accum` over fixed frames, folds a moving frame's own `fixedTransform()` into its first dof's origin, appends its `dofInfos()` (subsequent dof origins unchanged), and stores the fixed frames after the last joint in `end_tf_`. It exposes `joints()`, `dofs()`, `dof()`, bounds/velocity/acceleration/resolution accessors and `solveIK(pose, guess)` (which strips `end_tf_`).
- **Constraints** (C5): one serial chain; a zero-dof chain still creates a matching solver instance that reports `isValid() == false`.
- **Requirements** (R3): `solveIK(pose, guess)` targets the end frame; the explicit-frame overload converts the target to the chain base for a base whose pose is fixed under the chain's joints and rejects a moving base; `setIKSolverType` copies the current chain bounds into `ik_dofs_` and recreates the solver from it, so the chain model and the solver cannot disagree.
- **Acceptance** (T3): `SerialKinematicsTest.BuildsChainFromFrameTree`, `FixedToolFrameAfterTheLastJointIsCompensated`, `FixedChainHasZeroDof`, `MultiDofJointFoldsFixedTransformIntoFirstDofOnly`, `BoundSettersReachTheLiveSolverAndSurviveSolverRecreation`.
- **Caveats** (N3): a frame tree with a multi-dof joint exposes its dofs in order; if the frame type and `dofInfos()` disagree, `SerialKinematics` follows `dofInfos()`, not `Frame::dof()`.

### 3.1.4 F4 Solver interface and selection

- **Behaviour**: `IKSolver` provides unseeded and seeded `solve`, read-only `dofs()`, `isValid()`, `setCheckJointLimits()`, and `setDofBounds()`. `KinematicsBase` owns the instance, validates `q` against the dof count and bounds (syncing direct solver bound updates back into the chain first), forwards bound setters, exposes `ikSolver()` (const/non-const) and `setIKSolverType()`, and provides `setQ`/`getQ` against a `State`. `KinematicsBase::solveIK(pose, end, base, state, guess)` accepts an `end` that is the last joint or any descendant, and a `base` in the same tree whose pose is fixed relative the chain base (ancestor, sibling branch or fixed prefix); a base moved by the chain is rejected.
- **Constraints** (C6): no injection point or registry — `setIKSolverType` resets the old instance and the subclass builds the matching one; `None` leaves null.
- **Requirements** (R4): the reported type and the live instance never disagree; a wrong-size `q` in `setQ`/`validateQ` throws before writing; the explicit `solveIK` returns empty for frames outside the chain's tree, an `end` not below the last joint, or a moving base; direct solver bound updates are visible through the chain and survive solver recreation.
- **Acceptance** (T4): `SerialKinematicsTest.SolverInstanceAlwaysMatchesReportedType`, `ExplicitFrameOverloadCompensatesTheSameWay`, `ExplicitFrameOverloadAcceptsInnerEndAndSiblingBase`, `TheInitialGuessReachesTheSolver`, `UnboundedJointAcceptsTheIKSolution`.
- **Caveats** (N4): the explicit overload takes a `state` and needs the chain end and the query frames in the same tree root; `solveIK` returns an empty vector rather than throwing for a frame mismatch.

### 3.1.5 F5 Analytic Pieper IK

- **Behaviour**: `PieperIKSolver` converts the 6R axis/origin chain via `detail::mdhChainFromDofs`, validates the spherical-wrist class on the converted MDH table, solves the general 3R arm position (θ₁, θ₂, θ₃) for the wrist centre and the decoupled wrist (θ₄, θ₅, θ₆) branches, filters by limits and an internal FK check, deduplicates 2π-equivalent solutions, and orders them by wrapped angular distance from the seed. The arm solver uses polynomial elimination and bounded tangent-chart root isolation with geometry-scaled line/circle tolerances; each root recovers the joint-3 value from a line/circle intersection with the better-conditioned linear row, and the joint-1 value from horizontal alignment (or the in-bounds seed-nearest representative at the shoulder singularity). Near-folded wrists recover the small θ₅ from the off-diagonal rotation entries, and the folded-wrist branch selects the seed's θ₄, then (when it does not fit) walks the `w₆ = ±w₄ + c` family to a point inside both joints' limits. Returned values are the whole-turn representatives nearest the seed inside the bounds, verified against the physical axis/origin chain.
- **Constraints** (C6, C7): only six revolute joints; a coaxial consecutive pair is rejected; the converted table must have a spherical wrist (`mdh_[4].a = mdh_[4].d = mdh_[5].a = 0`), non-parallel wrist twists (`sin(mdh_[4].alpha) ≠ 0`, `sin(mdh_[5].alpha) ≠ 0`), and full generic wrist-centre positioning rank of joints 1-3 (C7).
- **Requirements** (R5): a non-zero nominal θ in the converted table is folded once into `theta_offset_` and removed from the reported `q`; a negative local z axis (or any non-z input axis) works through the conversion; general arm twists and link offsets are supported; the returned solution count is at most 8; verification keeps the nominal angle separate and evaluates the physical axis/origin chain so huge-angle canonicalization cannot lose it.
- **Acceptance** (T5): `PieperRobotClass.BaseRobotRoundTrip`, `AxisAndTranslationChainIsConvertedToMdh`, `ReorientedJointFramesDescribeTheSameRobot`, `JointAxisIsReadInTheJointsOwnFrame`, `NominalThetaOffsetIsRemovedFromTheReturnedQ`, `NegativeZAxisSolvesTheSameCommandedConfiguration`, `FoldedWristClampsSeedAndStillReproducesTheTarget`, `SolutionValuesAreTheRepresentativesNearestTheSeed`, `PieperRobotClass.GeneralThreeAxisArmGeometryIsSupported`, `PieperCompliantConfigurations.CanonicalTwistCombinations`, `PieperCompliantConfigurations.NonCanonicalTwists`, `PieperSingularConfigurations.SpecialJointConfigurations`, `PieperGeneralArm.RandomTwistAndLinkRoundTrip`, `PieperGeneralArm.BoundsExtremeSeedAndNonFiniteInputsStayFailClosed`, `PieperGeneralArm.ShoulderSingularityRespectsJointOneBounds`, `PieperGeneralArm.HugeSeedFoldedWristStaysPhysicallySound`, `PieperGeneralArm.ScaledRobotKeepsAtMostEightSolutions`, `PieperGeneralArm.NearFoldedWristSweepRecoversTheConfiguration`.
- **Caveats** (N5): at the folded wrist (θ₅ = 0/π) or a shoulder singularity (wrist centre on the base z axis), θ₄/θ₆ or θ₁ are unobservable; soundness (every returned solution's FK reproduces the target) is the max that can be asserted there, not that the generating configuration is recovered. Near-singular arm roots are merged within `kArmAngleTol` keeping the candidate with the smaller wrist-centre residual before wrist solving; the final physical FK check rejects a canonicalized value that no longer describes the same rotation.

### 3.1.6 F6 Iterative Jacobian IK

- **Behaviour**: `JacobianIKSolver` starts from the seed (or zero), computes FK and the geometric Jacobian per iteration, solves `(J Jᵀ + λ²I) y = e` by 6×6 Gaussian elimination with partial pivoting for `Δq = Jᵀ y`, clamps per-joint steps and (while limit checking is enabled) bounds, adapts λ and stops when every enabled `constraintMask` component is within `maxError()` (or the iteration budget is spent). A converged revolute value outside the box maps to its equivalent in-bounds representative before validation. Restarts up to `maxSeeds()` seeds (deterministic random). Returns at most one solution; clears `solutions` on failure; `maxSeeds() == 0` attempts nothing; an all-false mask fails closed.
- **Constraints** (C8): the task tolerance is per enabled component (position in the target's length unit, orientation in radians); the step clamp is 0.5 rad / 100 mm; prismatic seeds use the in-memory unit; intermediate bound clamping is active only while `setCheckJointLimits()` is true.
- **Requirements** (R6): already-converged seeds return immediately; positions unposed by an under-actuated arm are left to the damped least-squares best effort; the constraint mask zeroes both the error and the Jacobian columns of disabled components and must enable at least one component; disabling limit checking alone permits outside-bound solutions; free iterates crossing a whole turn return an in-bounds equivalent.
- **Acceptance** (T6): `Jacobian2DOFTest.*`, `Jacobian3DOFTest.*`, `Jacobian6DOFTest.*`, `JacobianLimitsTest.*`, `JacobianLimitEdgeTest.*`, `JacobianMaskEdgeTest.*`, `JacobianPrismaticTest.ALongPrismaticMoveConvergesWithinTheDefaultBudget`, `JacobianSeededTest.TheGuessIsTheFirstSeed`, `JacobianSeededTest.NoSeedsMeansNoAttempt`, `JacobianFullTurnTest.CrossingAFullTurnBoundaryContinuesThroughTheEquivalentAngle`, `JacobianZeroTest.FailedSolveClearsTheCallerVector`, `JacobianTuningTest.DefaultsAndSetters`.
- **Caveats** (N6): orientation error near π is represented by the log map; the solver stops at the first converging seed, so the result is not an exhaustive enumeration. With limit checking off, a solvable outside-bound target is accepted while a bounded target still draws deterministic random seeds inside the bounds as starting points.

### 3.1.7 F7 Joint limits and whole-turn equivalence

- **Behaviour**: `isBounded()` is true iff `lower < upper`; `equivalentInRange` picks the in-range representative of a revolute angle closest to zero (or snaps within tolerance onto the bound); `clampIntoRange` wraps revolute joints and clamps prismatic ones; `closestEquivalentInRange` picks the representative nearest a reference inside the bounds. `KinematicsBase` forwards bound setters to the live solver, `SerialKinematics::setIKSolverType` copies the current chain bounds into `ik_dofs_` before constructing the solver, `MotionDevice` reads bounds from its `kinematics_` model rather than copying them (empty when invalid).
- **Constraints** (C2, C9): limits are in the variable's own unit; a default `DofInfo` 0/0 is unbounded, accepted by `validateQ` and the solvers; `setCheckJointLimits(false)` bypasses the limit filter.
- **Requirements** (R7): a returned solution stays inside the stated bounds when checking is enabled (clamping/snapping within `kJointLimitTolerance`); crossing a full-turn boundary continues through the equivalent angle rather than stopping at a false wall; `closestEquivalentInRange` reports the value nearest the seed and snaps a candidate within the bound-snap tolerance onto the exact bound; huge finite angles preserve unit-circle equivalence or fail closed.
- **Acceptance** (T7): `PieperRobotClass.SolutionsRespectJointLimits`, `ReturnedSolutionIsWithinTheStatedLimitAtTheBoundary`, `JointLimitCheckingCanBeDisabled`, `JointRangeBeyondOneTurnIsAccepted`, `SerialKinematicsTest.UnboundedJointAcceptsTheIKSolution`, `JacobianFullTurnTest.CrossingAFullTurnBoundaryContinuesThroughTheEquivalentAngle`, `JointLimitUtilsTest.HugeFiniteAnglesPreserveUnitCircleEquivalence`, `JointLimitUtilsTest.LargeAngleBoundSnapHonoursLimitTolerance`.
- **Caveats** (N7): `validateQ` throws `std::runtime_error` for a wrong size and `std::invalid_argument` for an out-of-bound value; the two exception types are part of the current contract.

### 3.1.8 F8 DH transform conversion

- **Behaviour**: `mdhToTransform(dh, dd, dtheta)` and `sdhToTransform` build `Isometry3d` from DH parameters; `isMdhRepresentable`/`isSdhRepresentable` check finiteness, unit quaternion, valid tolerance and both rotation and translation residuals; `tryMdhFromTransform`/`trySdhFromTransform` extract parameters or return `std::nullopt` for the same invalid inputs. The MDH transform is `Rx(α)·Tx(a)·Rz(θ)·Tz(d)`; SDH is the far-end variant.
- **Constraints** (C10): MDH needs `R(0,2) = 0` and no yz residual along `(cosα, sinα)`; SDH needs `R(2,0) = 0` and no xy residual along `(−sinθ, cosθ)`; the unit-quaternion and structural tolerance is the supplied finite non-negative tolerance; NaN/Inf is rejected fail-closed.
- **Requirements** (R8): MDH outputs are SDH-rejected when the twist is not axial (and vice versa); a transform with an off-plane translation is rejected instead of silently dropping a component.
- **Acceptance** (T8): `MdhRoundtripTest.RandomParams`, `SdhRoundtripTest.RandomParams`, `UnrepresentableTest.MdhRejectsNonMdhRotation`, `UnrepresentableTest.SdhRejectsNonSdhRotation`, `UnrepresentableTest.MdhRejectsTranslationOffTheDPlane`, `UnrepresentableTest.SdhRejectsTranslationOffTheAPlane`, `CrossConventionTest.MdhTransformIsNotSdh`, `InvalidRotationTest.NonUnitQuaternion`, `InvalidRotationTest.ZeroQuaternion`, `InvalidRotationTest.NonFiniteTransformsAndToleranceAreRejected`.
- **Caveats** (N8): extraction returns an equivalent DH parameter set, not necessarily the originally authored angle/offset pair (θ/α modulo 2π and frame sign choices).

## 4. Public Interface

### 4.1 Frame and state

| Interface | Contract | Notes |
| --- | --- | --- |
| `Frame` | parent/child tree, fixed transform, `transform(state)`, `dofInfos()`, `frameInWorld`, `frameInFrame` | non-owning parent/child; cycle rejection |
| `DofInfo` | type, origin, unit axis, bounds (`isBounded`), dynamic limits | `lower >= upper` unbounded |
| `Q` | SmallVector joint vector with `dot`, `elemMul`, `concat`, `append`, `subQ`, `set`, `norm` | inline capacity 8 |
| `QState` | per-tree flat joint values; `setup`, `getQ`, `setQ`, `copyFrom`, `dofCount`, `jointCount` | `setQ` throws when unregistered or size mismatch |
| `State` | per-tree `QState` map; `setup(frame)`, `qstate(frame)`, `copyFrom` | keyed by tree root |

### 4.2 Chain and solver

| Interface | Contract | Notes |
| --- | --- | --- |
| `KinematicsBase` | `validateQ`, `joints`, `dofs`, `dof`, bounds/limits accessors, `ikSolverType`, `setIKSolverType`, `ikSolver`, bound setters, `solveIK` (virtual and explicit-frame), `setQ`, `getQ` | owns one solver; `setQ` validates size and bounds |
| `SerialKinematics` | `SerialKinematics(base, end)`, `solveIK(pose, guess)`, `setIKSolverType` | walks the frame path, folds fixed frames, stores `end_tf_` |
| `IKSolver` | `solve(target, solutions)` / `solve(target, solutions, seed)`, `dofs`, `isValid`, `setDofBounds`, `setCheckJointLimits`, `isCheckingJointLimits` | abstract; default seeded overload forwards to unseeded |
| `ClosedFormIKSolver` | base for analytic solvers | no extra members |
| `IterativeIKSolver` | `maxError`, `maxIterations`, `maxSeeds`, `isClampToBounds`, `constraintMask` and setters | defaults: 1e-6, 150, 8, true, all true |
| `PieperIKSolver` | constructor (validates the converted MDH class), seeded/unseeded `solve` | at most 8 solutions, seed-ordered |
| `JacobianIKSolver` | seeded/unseeded `solve` | at most 1 solution, deterministic restarts |

### 4.3 DH and workcell helpers

| Interface | Contract | Notes |
| --- | --- | --- |
| `DHParameter` | `a`, `alpha`, `d`, `theta` for MDH/SDH | value type |
| `mdhToTransform` | `Rx(α)·Tx(a)·Rz(θ+Δθ)·Tz(d+Δd)` | free function |
| `sdhToTransform` | SDH far-end transform | free function |
| `isMdhRepresentable` | rotation + translation MDH constraint | tolerance parameter |
| `isSdhRepresentable` | rotation + translation SDH constraint | tolerance parameter |
| `tryMdhFromTransform` | extracts `DHParameter` or `nullopt` | rejects non-unit quaternion |
| `trySdhFromTransform` | extracts `DHParameter` or `nullopt` | rejects non-unit quaternion |
| `Joint` | `transform(state)`, `transform(q)`, `dofInfos`, `setDofInfos`, `clone` | `transform(q)` enforces q size |
| `MotionDevice` | `homeQ`, bounds/limits from `kinematics()`, `kinematics()` | empty bounds when invalid |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | A joint's motion is `origin · Rot(axis, q)` (revolute) or `origin · Translate(axis·q)` (prismatic) with the axis in the dof's own input frame; `Joint::transform`, `SerialKinematics` and both solvers use this composition. |
| C2 | A joint range is bounded iff `lower < upper`; `lower >= upper` (including default 0/0) is unbounded. |
| C3 | Revolute variables/limits are radians; prismatic variables/limits are the in-memory length unit (mm by default), scaled only at the XML file boundary. |
| C4 | Frames and states are not thread-safe; frames are borrowed (`rptr`) and must outlive any state, chain or solver that references them. |
| C5 | `KinematicsBase::solveIK` returns zero, one or more feasible solutions — not an exhaustive enumeration; the iterative solver returns at most one. |
| C6 | The solver instance always matches `ikSolverType()`; `None` means a null instance. |
| C7 | `PieperIKSolver` accepts only six revolute joints with non-zero axes, rejects coaxial consecutive joints, and validates the 456 spherical-wrist class after MDH conversion: spherical wrist, non-parallel wrist twists, and generic 3D wrist-centre positioning rank of the first three joints (rejecting a wrist centre on the joint-3 axis, all arm axes parallel, coaxial consecutive arm axes, or all three arm axes concurrent at the base origin). |
| C8 | Iterative IK measures every enabled task component against `maxError()`; default step clamps are 0.5 rad and 100 mm; prismatic seeds use the in-memory unit; intermediate bound clamping is active only while joint-limit checking is enabled; an all-false constraint mask fails closed. |
| C9 | With joint-limit checking enabled, returned solutions lie in the stated `[lower, upper]` bounds. |
| C10 | MDH/SDH representability and extraction check finiteness, valid finite non-negative tolerance, unit quaternion, and both rotation and translation residuals. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | `Frame::frameInFrame` throws for a null frame or different tree roots; `addChild`/`removeChild` reject invalid or cyclic edits. |
| R2 | `State` keys by frame-tree root; `QState::setup` registers only frames with non-empty `dofInfos()`. |
| R3 | `solveIK(pose, guess)` targets the end frame; the explicit `(pose, end, base, state, guess)` overload accepts an inner end and a base whose pose is fixed relative the chain base (ancestor, sibling or fixed prefix), and rejects a moving base. |
| R4 | `setLowerBounds`/`setUpperBounds` propagate to the live solver; a direct solver `setDofBounds` syncs back to the chain bounds and survives solver recreation; `setQ` validates the whole vector before writing. |
| R5 | `PieperIKSolver` folds each converted row's nominal θ once; it supports general twist/link geometry for the first three joints within the 456 spherical-wrist class; returned `q` is the representative nearest the seed inside the bounds and the solution count is at most 8. |
| R6 | `JacobianIKSolver` returns immediately from an already-converged seed; `maxSeeds() == 0` means no attempt; an all-false constraint mask fails closed; disabling joint-limit checking alone permits outside-bound solutions; failure clears the output vector. |
| R7 | A revolute boundary crossing continues through the equivalent angle; an unbounded joint accepts any solved value. |
| R8 | A transform with a nonzero rotation or translation residual is rejected by the DH representability/extraction functions. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | `setIKSolverType(None)` leaves `ikSolver() == nullptr`; a non-`None` type has a live instance (which may report `isValid() == false` for a zero-DOF or unsupported chain). |
| N2 | `KinematicsBase::dof()` equals the sum of the joint dof counts and the size of `ik_dofs_`. |
| N3 | `SerialKinematics` folds a moving frame's fixed transform into its FIRST dof's origin only. |
| N4 | `PieperIKSolver`'s converted MDH table has `mdh_[i].theta == 0`; the nominal angle lives in `theta_offset_`. |
| N5 | A solution returned by `PieperIKSolver` has passed the internal FK pose check within `1e-4` position/rotation against the physical axis/origin chain with nominal angles kept separate; near-singular arm candidates are merged within `kArmAngleTol` keeping the smaller wrist-centre residual. |
| N6 | `MotionDevice`'s bounds/limits are read live from `kinematics_`, not cached copies. |
| N7 | `Joint::transform(q)` throws `std::invalid_argument` when `q.size() != dofInfos().size()`. |

## 6. Caveats and Traps

### 6.1 Axis frame convention

- **How it fails**: treating `DofInfo::axis` as a parent-frame vector makes the solver model a different robot (a rotated axis silently changes the manipulation map).
- **How to detect it**: compare a pose built through `Joint::transform` / `SerialKinematics` against the solver's own FK; the SDK tests use `forwardKinematicsAxes` (∏ `origin·Rot(axis,q)`).
- **How to prevent it**: the axis is defined in the dof's own input frame; normalise at the boundary (`XmlIOBase`, `IKSolver` constructor).

### 6.2 MDH conversion sign and angle offsets

- **How it fails**: an equivalent MDH table can carry ±π nominal θ offsets; reporting `w − θ₀` may land on another whole-turn representative (e.g. 2π instead of 0).
- **How to detect it**: compare raw `q` values against the seed, not only `normalizeAngle(sol − q)`; a UI's raw-distance nearest selection exposes it.
- **How to prevent it**: `closestEquivalentInRange(sol, seed, dof)` at the solver boundary; the `SolutionValuesAreTheRepresentativesNearestTheSeed` test pins it.

### 6.3 Joint-limit boundary wraparound

- **How it fails**: clamping at ±π stops a joint at a false wall when the shortest path crosses the other side of a full-turn range.
- **How to detect it**: a reachable target fails with `solve == false` despite an in-range equivalent angle; the iterative solver's `±π` failure rate exposes it.
- **How to prevent it**: `equivalentInRange` (in `JointLimitUtils.hpp`) is the one whole-turn helper used by both solvers' clamping/convergence; keep the wrap arithmetic in that file.

### 6.4 Coaxial consecutive joints

- **How it fails**: two joints on the same line leave the chain with five effective degrees of freedom, so no MDH model exists.
- **How to detect it**: `mdhChainFromDofs` returns `std::nullopt` and `isValid()` is false.
- **How to prevent it**: validate definition topology; the `CoaxialConsecutiveJointsAreRejected` test pins the refusal.

### 6.5 State and frame lifetime

- **How it fails**: a `State`, `SerialKinematics` or solver holds a raw frame pointer; releasing or replacing frames (a device re-init) leaves it dangling.
- **How to detect it**: rebuild the state and chain in `Device::init`; `MotionDevice::initMotion` constructs a new `SerialKinematics` after the device is set up.
- **How to prevent it**: callers must attach a state to the same tree root and never hold it across a frame-tree replacement (`State` keys by root pointer).

### 6.6 Unbounded joint sentinel

- **How it fails**: treating the default `DofInfo` pair (0, 0) as a hard `[0, 0]` range rejects every non-zero solution from a solver that treats it as unbounded.
- **How to detect it**: `isBounded()` is the only test; `validateQ`, the solvers and `homeQ` all use it.
- **How to prevent it**: never compare `lower < upper` locally; call `isBounded()`.

### 6.7 XML quaternion and axis precision

- **How it fails**: a stored quaternion that is off unit by more than `tryMdhFromTransform`'s tolerance makes a device's origin unrepresentable; an unnormalised axis scales a prismatic translation and the Jacobian column.
- **How to detect it**: the `tryMdhFromTransform`/`trySdhFromTransform` unit check and the solver's unit-axis contract.
- **How to prevent it**: normalise both at the file boundary (`XmlIOBase::parsePose`/`parseJoint`).

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Require every joint's `DofInfo::origin` to be an MDH row for the analytic solver | Real definitions store plain translations and arbitrary axes (URDF style); the physical axes still define an MDH model, so the conversion is the right home (`G1`, `G9`) | — |
| D2 | A solver registry or caller-injected `IKSolver` instance | Two sources of truth for "which solver runs"; one enum plus one owned instance keeps the reported type and live instance in step (`G4`, `G8`) | — |
| D3 | RobWork-style `IKMetaSolver` / `AmbiguityResolver` layering | No consumer in this product; adds policy and failure modes without a selected solver need (`G8`) | — |
| D4 | Exhaustive enumeration from the iterative solver | The contract is "zero, one or more feasible solutions"; stopping at the first converging seed is the real-time trade-off (`G4`, `G8`) | — |
| D5 | Treat default `DofInfo` 0/0 as a hard `[0, 0]` limit | The model's documented unbounded sentinel; a default joint must accept any solved value (`G1`, `G4`) | — |
| D6 | True Levenberg-Marquardt with trial-step accept/reject now | The current DLS step is lighter (one FK per iteration); revisit when convergence quality on near-singular targets is measured (`G10`) | — |
| D7 | Product-of-exponentials FK/Jacobian instead of MDH conversion | PoE would remove the DH convention, but the MDH conversion already makes the analytical class reachable with existing derivation and tests; no second model is needed (`G8`, `G9`) | — |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | Frame tree cycles, world/relative frames and fixed transforms | `FrameTest.*`, `SerialKinematicsTest.AJointsOwnFixedTransformIsPartOfItsOrigin` |
| T2 | Per-tree joint state and set/get | `QStateTest.*`, `WorkcellTest.DeviceGetSetQ`, `SerialKinematicsTest.GetQReadsAnAbsentJointAsZeroWithoutShiftingTheRest`, `WorkcellTest.GetQKeepsOneSlotPerDofWhenAJointIsAbsentFromTheState` |
| T3 | Chain flattening, end offset and explicit frame conversion | `SerialKinematicsTest.FixedToolFrameAfterTheLastJointIsCompensated`, `SerialKinematicsTest.ExplicitFrameOverloadCompensatesTheSameWay`, `SerialKinematicsTest.ExplicitFrameOverloadAcceptsInnerEndAndSiblingBase`, `SerialKinematicsTest.ExplicitFrameOverloadRejectsAMovingBaseFrame`, `SerialKinematicsTest.MultiDofJointFoldsFixedTransformIntoFirstDofOnly` |
| T4 | One solver type/instance and bound propagation | `SerialKinematicsTest.SolverInstanceAlwaysMatchesReportedType`, `SerialKinematicsTest.BoundSettersReachTheLiveSolverAndSurviveSolverRecreation` |
| T5 | Analytic Pieper class, general 3R arm and MDH conversion | `PieperRobotClass.AxisAndTranslationChainIsConvertedToMdh`, `PieperRobotClass.ReorientedJointFramesDescribeTheSameRobot`, `PieperRobotClass.NominalThetaOffsetIsRemovedFromTheReturnedQ`, `PieperRobotClass.GeneralThreeAxisArmGeometryIsSupported`, `PieperCompliantConfigurations.CanonicalTwistCombinations`, `PieperGeneralArm.RandomTwistAndLinkRoundTrip`, `PieperGeneralArm.ShoulderSingularityRespectsJointOneBounds`, `PieperGeneralArm.HugeSeedFoldedWristStaysPhysicallySound`, `PieperGeneralArm.ScaledRobotKeepsAtMostEightSolutions`, `PieperGeneralArm.NearFoldedWristSweepRecoversTheConfiguration` |
| T6 | Iterative Jacobian IK across DOF counts and masks | `Jacobian6DOFTest.BentConfig_ReturnsSolutions`, `Jacobian3DOFTest.PositionOnlyMaskIgnoresOrientation`, `JacobianMaskEdgeTest.AllDisabledConstraintMaskFailsClosed`, `JacobianLimitEdgeTest.DisablingLimitCheckingAloneAllowsAnOutsideSolution`, `JacobianSeededTest.TheGuessIsTheFirstSeed`, `JacobianZeroTest.FailedSolveClearsTheCallerVector` |
| T7 | Joint-limit boundaries and whole-turn wrap | `PieperRobotClass.ReturnedSolutionIsWithinTheStatedLimitAtTheBoundary`, `JacobianFullTurnTest.CrossingAFullTurnBoundaryContinuesThroughTheEquivalentAngle`, `SerialKinematicsTest.UnboundedJointAcceptsTheIKSolution` |
| T8 | DH transform round-trip and representability | `MdhRoundtripTest.RandomParams`, `SdhRoundtripTest.RandomParams`, `UnrepresentableTest.MdhRejectsTranslationOffTheDPlane` |
| T9 | Real device definition uses the recorded analytic solver | `DeviceIOTest.LoadsCommittedPackage` (IRB package: `iksolver="Pieper"` valid) |
| T10 | The Robot Studio teaching panel writes the solved pose | `RobotStudioTest.TheTeachingPanelSolvesThePoseItsRowsState` |
| T11 | A derived device clears on a null definition | `WorkcellTest.InitWithANullDefinitionClearsTheDevice` |

## 9. Status and Evolution

### 9.1 Current Status

The frame tree, `QState`/`State`, `SerialKinematics`, `IterativeIKSolver`/`JacobianIKSolver`, the MDH conversion and `PieperIKSolver` with its general 3R arm position subproblem, and the shared joint-limit helpers are landed and covered by `test_robotics_core`, `test_robotics_io`, `test_robotstudio` and the Robot Studio GUI cases. `test_robotics_core` is green; the committed IRB package loads with its recorded `Pieper` solver valid (the `DeviceIO` fallback applies only to chains that fail the converted class checks, such as a two-joint chain).

### 9.2 Known Gaps and Backlog

- `RS1` (in `../backlog/robotstudio.md`): multi-dof joint per-dof state beyond the folded single-origin representation.
- `RS11` (a known gap in `robotstudio.md` §9.2): branched device definitions / multiple end frames; `MotionDevice` builds one serial chain from the base to the first end.
- Open items for this module are tracked in `../backlog/robotics-kinematics.md`: trigger-gated `T1`-`T4` for other concurrent-axis triples, parallel triples, general 6R analytic coverage and solver diagnostics. Additional known gaps outside that backlog: singularity classification and null-space secondary tasks.
- `Frame::dof()` (type-derived) vs `dofInfos().size()` can disagree after `Joint::setDofInfos`; the solvers follow `dofInfos().size()`.

### 9.3 Compatibility and Migration

- Existing public signatures on the kinematics SDK are unchanged; `IKSolver` gained `setDofBounds`, its protected constructor body moved out of the SDK header into `IKSolver.cpp`, and the shared pose validator moved to the private `PoseValidation.hpp` (out-of-tree subclasses no longer see that protected helper). `PieperIKSolver`, `KinematicsBase` and `MotionDevice` private layouts changed (added MDH base/end transforms, removed cached bounds and `axis_sign_`), so out-of-tree binaries must be rebuilt against the current `vnRoboticsCore`.
- Behavioural widenings and corrections: `PieperIKSolver` now accepts any 6R axis/origin chain that converts to the 456 spherical-wrist class (including arbitrary axes, negative local z axes, general arm twists/link offsets, a₂ = 0 with skew axes, and α₃ = 0 or d₄ = 0 with a₃ ≠ 0); previously it required an MDH-form origin, a ±z axis, and planar/PUMA arm geometry. It verifies final candidates against the physical axis/origin chain so huge seeds cannot hide nominal-offset loss, chooses an in-bounds shoulder representative, and handles near-folded wrists and scaled robots within the at-most-eight contract. `JacobianIKSolver` wraps revolute boundary crossings, honors `setCheckJointLimits(false)` without also disabling clamping, and fails closed on an all-false mask; both solvers clear `solutions` on failure and treat default 0/0 bounds as unbounded. `KinematicsBase` rejects a base moved by the chain in the explicit-frame overload and syncs direct solver bound updates back to the chain. `JointLimitUtils` snaps huge-angle candidates within the bound tolerance or fails closed, and DH representability/extraction plus extreme finite axis normalization reject non-finite/non-isometry input and normalize scale-safely.
- `Joint::transform(q)` now throws `std::invalid_argument` on a q-size mismatch instead of returning the fixed transform; `DeviceIO` no longer falls back to `Iterative` for the committed IRB fixture because its recorded `Pieper` solver is valid.

## 10. References

### 10.1 Code

- `src/robotics/core/sdk/vine/robotics/kinematics/Frame.hpp`, `Q.hpp`, `QState.hpp`, `State.hpp`, `DofInfo.hpp`
- `src/robotics/core/sdk/vine/robotics/kinematics/KinematicsBase.hpp`, `SerialKinematics.hpp`, `IKSolver.hpp`, `ClosedFormIKSolver.hpp`, `IterativeIKSolver.hpp`, `PieperIKSolver.hpp`, `JacobianIKSolver.hpp`
- `src/robotics/core/sdk/vine/robotics/kinematics/DHParameter.hpp`, `DHTransformConverter.hpp`
- `src/robotics/core/src/kinematics/*.cpp`, `MdhChainConverter.hpp`, `ThreeAxisArmSolver.hpp`, `JointLimitUtils.hpp`, `PoseValidation.hpp`
- `src/robotics/core/src/workcell/Joint.cpp`, `MotionDevice.cpp`
- `tests/test_robotics_core/*.cpp`, `tests/test_robotics_io/DeviceIOTest.cpp`

### 10.2 Documents and ADRs

- `.ai/memory/robotics-kinematics.md` — current facts, test recipes and traps
- `.ai/design/robotics-io-design.md`, `.ai/design/robotics-proximity-design.md` — neighbouring modules
- `.ai/design/robotstudio.md` — the product surface that consumes IK (`RS1`, `RS11`)
- `.ai/bugs/kinematics-*.md` — past defect postmortems

### 10.3 External Sources

- R. P. Paul & H. Zhang, "Computationally efficient kinematics for manipulators with spherical wrists" (1986); D. L. Pieper, "The kinematics of manipulators under computer control" (1969) — spherical-wrist decoupling.
- J. J. Craig, *Introduction to Robotics: Mechanics and Control* — modified DH convention and frame assignment.
- P. Corke, *Robotics, Vision and Control* / Robotics Toolbox — `ikine6s`, numerical IK and DH conventions.
- K. M. Lynch & F. C. Park, *Modern Robotics: Mechanics, Planning, and Control* — geometric Jacobian, product of exponentials, singularities.
- B. Siciliano, L. Sciavicco, L. Villani & G. Oriolo, *Robotics: Modelling, Planning and Control* — differential kinematics and damped least squares.
- L. Beeson & B. Ames, "TRAC-IK: An open-source library for improved solving of generic inverse kinematics" (2015) — complementary solvers and seed restarts.
- S. Chiaverini, "Singularity-robust task-priority redundancy resolution for real-time kinematic control of robot manipulators" (1997); C. W. Wampler, "Manipulator inverse kinematic solutions based on vector formulations and damped least-squares methods" (1986) — damped least squares.
- T. Sugihara, "Solvability-unconcerned inverse kinematics by the Levenberg–Marquardt method" (2011) — singular/unsolvable targets.
- RobWork `invkin` (`PieperSolver`, `JacobianIKSolver`, `IKMetaSolver`), Orocos KDL (`ChainIkSolverPos_LMA`, `ChainIkSolverPos_NR_JL`), ROS URDF joint origin/axis conventions — reference implementations and data-model conventions.
