# Bug: `setMaxSeeds(0)` still tries the zero seed

- **Status**: Fixed (2026-12-02); `JacobianSeededTest.NoSeedsMeansNoAttempt` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `JacobianIKSolver.cpp`, `IterativeIKSolver.hpp`

## Symptom and impact

`maxSeeds()` is documented as "how many seed configurations the solver may try"
(`IterativeIKSolver.hpp:63-81`), but setting it to zero still runs one full solve from the clamped
zero configuration. A caller that disables all restarts therefore gets a successful `solve()` and
one solution when it expects none.

## Root cause

The zero seed is executed before the loop that consumes `maxSeeds()`:

```334:342:src/robotics/core/src/kinematics/JacobianIKSolver.cpp
    // -------- Seed 0: zero (clamped to limits) --------
    for (size_t i = 0; i < n; ++i) {
        if (dofs_[i].lower < dofs_[i].upper)
            q[i] = std::clamp(0.0, dofs_[i].lower, dofs_[i].upper);
        else
            q[i] = 0.0;
    }
    if (solveFromSeed(dofs_, target, *this, solutions, T_chain, p_world, z_world, Jc, q, dq))
        return true;

    // -------- Seeds 1..maxSeeds()-1: uniform random within limits --------
    for (int seed = 1; seed < maxSeeds(); ++seed) {
```

The loop correctly covers `maxSeeds() - 1` additional seeds only when `maxSeeds() >= 1`.

## Suggested fix

Decide the contract explicitly. If zero means "no attempts", guard both the fixed seed and the
loop behind `if (maxSeeds() <= 0) return false;`. If at least one seed is always required, enforce
`maxSeeds() >= 1` in `setMaxSeeds` (clamp or throw) and document it.

## Verification plan

- On a robot solvable from the zero configuration, `setMaxSeeds(0)` makes `solve()` return false
  with an empty `solutions` vector (under the "no attempts" contract).
- `setMaxSeeds(1)` still solves exactly from zero; `setMaxSeeds(8)` preserves current behaviour.
