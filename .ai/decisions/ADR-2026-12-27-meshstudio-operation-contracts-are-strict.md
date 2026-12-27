# ADR-2026-12-27: MeshStudio operation results are two-valued and cancellation is atomic

- Status: accepted (landed; `MESHSTUDIO_KIT_ABI_VERSION` 5u -> 6u)
- Date: 2026-12-27
- Related: `../design/meshstudio.md`, `../design/meshstudio-editing.md`, `../design/base-progress.md`,
  `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`,
  `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md`,
  `ADR-2026-12-01-meshstudio-simplification-is-vertex-clustering.md`

## Background

`OperationResult` carried three fields: `ok`, `changed` and `implemented`. The third was documented as "declared but
not built" and mapped to `NotApplicable` by the command layer, but no in-tree operation ever produced
`implemented == false`; it was a third state for a condition the product cannot reach. Meanwhile the base
`Operation::apply()` contract promised that cancellation leaves the model in its pre-run state, while
`generateNormals()` deliberately kept meshes it had already authored when a run stopped part-way. Its smooth mode
also always reported `changed == true` even when the new normal channel equalled the existing one. The
simplification resolution search skipped every candidate above its grid cap when the target exceeded the cap's
capacity, silently returning resolution 2 (the coarsest grid) for a large model. These were contract defects: the
command layer could not rely on one result shape or on a stopped edit leaving the document unchanged.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep `implemented` and partial cancellation; only fix wording | No ABI change | Two result vocabularies remain; a declared-but-unbuilt state has no producer; cancellation can dirty a document (`G4`, `G8`) |
| B. Remove `implemented`; keep per-operation cancellation semantics | One outcome shape; each algorithm can choose partial work | The base `Operation` cancel promise stays false for normals, and callers cannot assume an unstopped model after cancellation (`G4`) |
| C. Remove `implemented`; make every in-place operation atomic on cancellation; report no-op normals; clamp the clustering search | One two-valued result; cancellation means "nothing happened" for every built-in edit; large-target simplification stays within the legal grid; no dead field | Cancelling normals discards computed work (kept in a local stage until commit); `MESHSTUDIO_KIT_ABI_VERSION` moves to 6u; one old ABI field disappears |
| D. Raise the clustering cap or keep the skip branch | No test change | Any fixed cap has a band above it where all candidates are skipped; the bug returns for a larger model (`G10`, `G11`) |

## Decision

Choose **C**:

1. **`OperationResult` is `{ ok, changed, message }`.** A refusal is `ok == false` and maps to `Failed`; a no-op is
   `ok == true`, `changed == false` with a diagnostic and leaves the document clean; a completed edit is
   `ok == true`, `changed == true` and is announced once. The dead `implemented` field and its mapping are removed
   from `OperationResult`, `runOperations()` and `commitMeshEdit()`.
2. **In-place cancellation is atomic for every built-in operation.** `generateNormals()` computes and stages its
   normals (or replacement entries) without writing them back; it returns `ok == true`, `changed == false` and a
   cancellation message when the range stops the run, so every mesh stays byte-identical. This matches `simplify()`
   and the base `Operation` contract. A completed earlier step in `runOperations()` still stands, because each
   completed step is itself a whole operation; the chain stops before the next step.
3. **Normals report whether the model actually changed.** Smooth mode compares the computed normal channel with the
   source channel; flat mode compares the rebuilt soup with the source assignment. A second smooth run or an
   already-flat soup answers `changed == false` with a diagnostic instead of dirtying the document. Flat mode still
   documents that a channel whose length disagrees with the positions is dropped, and a quad/mixed source is
   normalized to triangles.
4. **The clustering search clamps candidates into the legal grid.** `clusterResolutionCandidates(target)` clamps
   `ceil(sqrt(target))` to `[2, 4096]` before forming the lower/estimate/upper candidates; no candidate is skipped
   for exceeding the cap, so a large target measures the finest legal grids instead of falling back to resolution 2.
5. **Option naming matches the operation.** `NormalsOptions` becomes `GenerateNormalsOptions`, matching
   `GenerateNormalsOperation` and `generateNormals()`.
6. **ABI and tests.** `MESHSTUDIO_KIT_ABI_VERSION` moves 5u -> 6u for the `OperationResult` layout/removal and the
   options rename; `meshstudio::Kit` consumers rebuild. Tests assert cancellation leaves every mesh untouched, a
   second smooth run reports no change, and the resolution candidates stay within the grid cap.

## Consequences

- Good:
  - Every in-place operation has the same result contract and cancellation postcondition; a command can map
    `OperationResult` in one place without a third "not built" branch.
  - Cancelling `generate_normals` no longer dirties the document or leaves half-authored meshes.
  - A huge simplification target no longer collapses to resolution 2; the grid cap is a stated bound rather than a
    silent fallback.
  - The public options name reads as the operation it configures.
- Bad / cost:
  - Smooth normals keeps two arrays (existing and computed) during a run; the transient cost is O(vertices) and the
    operation was already O(vertices).
  - Removing `OperationResult::implemented` and renaming `NormalsOptions` is a breaking product SDK change;
    pre-release SDK consumers rebuild against revision 6.
  - A cancelled `generate_normals` discards work already computed; the contract favors a clean model over partial
    progress.
- Trigger to revisit:
  - A real producer appears for conditional/not-built operations in an out-of-tree plugin; add availability there
    rather than restoring a field every built-in operation leaves true.

## Evidence

- Design: `.ai/design/meshstudio.md` 2.5, 2.16, 4.1, 5.1 C16, 6.3 P3, 7 D18, 9.3;
  `meshstudio-editing.md` 2.4; `base-progress.md` 2.7.
- Code: `src/apps/meshstudio/kit/sdk/meshstudio/kit/Operation.hpp`, `Operations.hpp`,
  `src/apps/meshstudio/kit/src/GenerateNormals.cpp`, `Simplify.cpp`, `RunOperations.cpp`, `OperationDetail.hpp`,
  `src/apps/meshstudio/plugins/meshstudio/src/commands/MeshCommandSupport.hpp`.
- Tests: `tests/test_meshstudio/MeshOperationsTest.cpp`
  (`GeneratingSmoothNormalsTwiceReportsNoChangeOnTheSecondRun`,
  `CancellingNormalsMidRunLeavesTheModelUntouched`,
  `ResolutionCandidatesClampToTheGridCapForHugeTargets`);
  `tests/test_gui/MeshStudioTest.cpp` (`AModelEditAnswersAndAnnouncesFromOnePlace`).
