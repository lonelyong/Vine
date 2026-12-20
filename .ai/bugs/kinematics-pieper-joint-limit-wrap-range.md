# Bug: Pieper joint-limit validation only tries `k` in `-1..1`

- **Status**: Fixed (2026-12-02); `PieperRobotClass.JointRangeBeyondOneTurnIsAccepted` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `PieperIKSolver.cpp`

## Symptom and impact

Analytic IK normalises joint angles to `(-π, π]`. When a joint's configured range spans more than
one full turn around zero, an equivalent angle outside `q_raw ± 2π` is still legal but is rejected,
so `solve()` drops valid solutions.

## Root cause

Both the limit check and the snap-to-limit helper hard-code three candidates:

```95:125:src/robotics/core/src/kinematics/PieperIKSolver.cpp
inline double snapToLimits(double q_raw, double lower, double upper)
{
    if (!(lower < upper))
        return q_raw;
    for (int k = -1; k <= 1; ++k) {
        double qk = q_raw + k * math::PI_TWO;
        if (qk >= lower - kJointTol && qk <= upper + kJointTol)
            return qk;
    }
    return q_raw;
}

inline bool checkJointLimits(const std::array<double, 6>& q_raw, std::span<const DofInfo> dofs)
{
    ...
        for (int k = -1; k <= 1; ++k) {
            double qk = q_raw[i] + k * math::PI_TWO;
            ...
        }
```

## Suggested fix

Compute the `k` range from the bounds (`k_min = ceil((lower - q_raw - tol)/2π)`,
`k_max = floor((upper - q_raw + tol)/2π)`) and use it in both helpers; keep a fast path for the
common `k = 0` case. Share one helper so checking and snapping cannot disagree.

## Verification plan

- One joint with `lower = -8π`, `upper = 8π` and a reachable target whose raw solution is near
  `π`: the solution is accepted and snapped into the range.
- A target requiring a genuinely out-of-range angle is still rejected.
