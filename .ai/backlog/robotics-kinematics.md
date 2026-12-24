# Robotics kinematics backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.
>
> Current design: `../design/robotics-kinematics-design.md`. Module facts and verification recipe:
> `../memory/robotics-kinematics.md`.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T1 | Concurrent-axis triples outside 456 | Detect the consecutive triples `(1,2,3)`, `(2,3,4)` and `(3,4,5)` that meet at one point (with a numerical tolerance), and solve the corresponding class by chain reversal/frame change where it reduces to the 456 solver, or by a dedicated elimination derivation otherwise. Preserve joint signs, nominal offsets, branch ordering, limits and FK verification. Record the priority when several triples qualify and deduplicate equivalent solutions. | A concrete robot definition with a concurrent triple outside 456 is required by a product and the iterative solver cannot meet the required branch completeness, accuracy or real-time budget. | `../design/robotics-kinematics-design.md` 1.3, 9.2 |
| T2 | Parallel consecutive triple | Detect any consecutive three axes that are parallel or anti-parallel (including coaxial degeneracy), derive the parallel-family closed form or low-degree polynomial, and handle its singular branches and solution bounds. Distinguish a structural degeneracy from a solvable parallel class. | A product robot definition contains a parallel consecutive triple and needs analytic branch completeness rather than the iterative fallback. | `../design/robotics-kinematics-design.md` 1.3, 9.2 |
| T3 | General 6R analytic coverage or offline generation | Evaluate and, if triggered, adopt an offline-generated analytic solver (IKFast-style symbolic elimination) or a general 6R subproblem-decomposition solver for offset-wrist/non-Pieper six-axis robots. Measure generated-code size, build cost, numerical conditioning, singularity behaviour, joint-limit semantics and seed ordering before choosing; keep the existing runtime solver selection and iterative fallback. | A product robot catalog contains non-Pieper 6R models whose numerical solver cannot meet the required accuracy, branch completeness or cycle time, or the number of analytic models makes hand-written per-family solvers unmaintainable. | `../design/robotics-kinematics-design.md` 1.3, 9.2; `G8`, `G10` |
| T4 | Solver diagnostics and explicit hybrid policy | Expose a solver status/residual diagnosis or an explicit analytic/numerical preference at the existing `IKSolverType` boundary when callers need to distinguish "unsupported model" from "no solution from this seed". Keep the current one-instance-per-type contract and do not add a registry without a consumer. | A caller must present a refusal reason or choose an iterative retry after an analytic model is unsupported or fails to converge, and the current `bool` result plus `solutions.empty()` is insufficient. | `../design/robotics-kinematics-design.md` 2.4, 9.2; `G4`, `G8` |

## Criterion reminders

- Every trigger-gated item waits for its observable trigger (`G8`).
- `PieperIKSolver` covers the 456 spherical-wrist class with the general 3R arm position subproblem; classes outside
  it remain trigger-gated here and `JacobianIKSolver` stays the general numerical fallback. Documentation must keep
  that boundary explicit until the corresponding item lands.
- When any item lands, update the living design page, memory notes, the index in `.ai/README.md`, and run the `.ai`
  documentation gates; do not add dates or historical status to design or backlog files.
