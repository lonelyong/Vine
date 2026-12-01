# Bug: `lower == upper == 0` means "unbounded" to the IK solvers but "locked at zero" to the workcell

- **Status**: Fixed (2026-12-02); `SerialKinematicsTest.UnboundedJointAcceptsTheIKSolution` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`, `src/robotics/core/workcell`
- **Files**: `DofInfo.hpp`, `JacobianIKSolver.cpp`, `PieperIKSolver.cpp`, `KinematicsBase.cpp`, `MotionDevice.cpp`

## Symptom and impact

A default-constructed `DofInfo` has `lower = upper = 0`. Both IK solvers interpret a non-increasing
range as "no joint limit" (`JacobianIKSolver.cpp:102,286,348`; `PieperIKSolver.cpp:97,111`), so they
happily return non-zero joint values. `KinematicsBase::validateQ` treats the same pair as a hard
bound (`KinematicsBase.cpp:22`), so writing that solution with `setQ` throws. `MotionDevice` also
treats it as a hard bound when deriving `homeQ()` (`MotionDevice.cpp:69-74`), producing a zero home
for a joint the solver considers free. A device loaded with missing `<limit>` attributes therefore
has IK that cannot be applied through the normal state API.

## Root cause

`DofInfo` gives no explicit sentinel for "unbounded" (`DofInfo.hpp:20-21`), and the two consumers
invent opposite meanings for the default pair:

```20:21:src/robotics/core/sdk/vine/robotics/kinematics/DofInfo.hpp
    double           lower{};
    double           upper{};
```

```99:104:src/robotics/core/src/kinematics/JacobianIKSolver.cpp
bool withinBounds(std::span<const DofInfo> dofs, std::span<const double> q)
{
    for (size_t i = 0; i < dofs.size(); ++i) {
        if (!(dofs[i].lower < dofs[i].upper))
            continue;                       // "unbounded"
```

```21:24:src/robotics/core/src/kinematics/KinematicsBase.cpp
    for (std::size_t i = 0; i < dof(); ++i) {
        if (q[i] < lower_bounds_[i] || q[i] > upper_bounds_[i]) {
            throw std::invalid_argument("KinematicsBase::validateQ, q is out of the allowed bounds.");
```

## Suggested fix

State one representation in `DofInfo`: either an explicit flag/`std::optional` pair for unbounded
joints, or a documented sentinel (`lower >= upper` means unbounded) that every consumer uses.
Update `validateQ`, `MotionDevice::home_q_`, both solvers and the XML loader to the same rule; add
the sentinel to `DofInfo`'s Doxygen comment.

## Verification plan

- A chain with one default `DofInfo`: `solveIK` returns a non-zero solution and `setQ(solution, state)`
  succeeds (or the solver rejects it if `lower == upper` is defined as locked) — one contract, both
  paths.
- `MotionDevice::homeQ()` agrees with the chosen contract.

## Design constraints

- `G1`: "is this joint limited?" must have one answer shared by IK and the state API.
- `G4`: a default value that silently means different things in two layers has no clear interface
  semantics.
