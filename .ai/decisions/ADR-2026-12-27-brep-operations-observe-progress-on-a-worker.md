# ADR-2026-12-27: B-rep runtime operations observe progress; BrepStudio edits compute on a worker and commit on the main thread

- Status: accepted
- Date: 2026-12-27
- Related: `../design/brep-source.md` 2.5 / 2.6 / 3.7 / 4.2 / 5, `../design/brepstudio.md` 2.3 / 3.6 / 3.7, `../design/brep-operations.md` 2.1 / 2.12, `../design/base-progress.md` 2.7, `../design/appfw-progress.md`, `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`, `src/base/brep/sdk/vine/brep/Tessellation.hpp`, `src/base/brep/src/Tessellation.cpp`, `src/apps/brepstudio/plugins/brepstudio/src/BrepDocument.hpp`

## Background

The shared progress vocabulary is established: a caller carves a `vn::progress::ProgressRange` from its
`OperationProgress` / `ProgressHost` and passes it by value; the callee consumes it, opens its own
`ProgressScope` and observes cancellation from the same range. `brepio` already reads files that way, and the
BrepStudio reload command is `LongRunning`.

The B-rep runtime half did not follow that rule:

- `brep::tessellateToAssembly()` / `tessellateToModel()` / `tessellateToMesh()` and `brep::deleteFaces()` took
  no progress range. A large projection or edit could neither report completion nor stop when the user pressed
  Cancel; the product's reload/projection stage reported nothing and only checked cancellation between stages.
- `TessellationCache` is documented as single-thread-only, while `BrepDocument` owns one and passes it to the
  edit operation. Running an edit off the application thread would read and write that cache from two threads.
- `BrepDocument::deleteFaces()` both computes (kit edit + projection through the cache) and commits (history,
  source+projection install, broadcast). An edit command calling that method from a worker would mutate the
  document and fire `changed` on the worker; a synchronous command would block the application thread, so the
  progress bar could not paint and Cancel could not fire (`appfw-command-manager.md` 2.9).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A `brep` long operations accept `vn::progress::ProgressRange` (base progress dependency is intentional); the mesher and loops observe progress/cancellation; `TessellationCache` is internally synchronized; `BrepDocument` splits an immutable `editRequest()` from a main-thread revision-checked `commitEdit()`; edit commands are `LongRunning` and use the shared appfw worker bridge | Real progress/cancellation reaches base operations without a UI dependency; a worker computes over immutable snapshots, the document commits on the application thread; unchanged bodies still share the cache; one plan for both deletion and offset | `vn::Progress` becomes a PUBLIC dependency of `brep`; cache lookups/stores take a mutex; edit commands grow the worker-hop pattern instead of a synchronous call |
| B Let BrepStudio wrap `brep` calls with progress/cancel at the boundary only | No base API change | Cancellation cannot interrupt a large body mesh/projection; the bar stalls until the call returns; the seam is a second progress implementation |
| C Put progress and stop state in `TessellationOptions` | No new parameter | Mixes run-scoped state with configuration (`G14`); every option comparison/cache key carries live cancellation state |
| D Give each worker its own cache copy | No lock in the cache | Loses the document's cross-edit reuse and can duplicate large mesh buffers across revisions |
| E Keep edits synchronous on the application thread | Smallest product change | UI freezes during long backend edits/projections; progress and cancel are impossible |

## Decision

**Option A.**

- `brep` gains a PUBLIC `vn::Progress` link. Long entry points accept a trailing `vn::progress::ProgressRange`
  overload: `tessellateToAssembly(assembly, options, cache, progress)`, `tessellateToModel(shape, options,
  progress)`, `tessellateToMesh(shape, options, progress)`, `deleteFaces(body, face_ids, progress)` and
  `offsetFace(body, face_id, distance, progress)`. Existing overloads forward an empty range so current callers
  and ABI layouts stay valid. A range is consumed by the call; a cancelled tessellation returns null and a
  cancelled edit returns a refusal with no new body. Cancellation is observed at phase/body boundaries, inside
  extraction loops and through OpenCASCADE's `Message_ProgressIndicator` adapter for `BRepMesh_IncrementalMesh`,
  so a long mesh can be stopped while it runs; an edit's backend step is observed before and after it.
- `TessellationCache` synchronizes its entry map and LRU list with an internal mutex; lookups and stores copy
  derived data under the lock and never hold it during backend tessellation. The cache remains a derived,
  bounded, externally owned store; concurrent callers observe the same answers.
- `BrepDocument` exposes an immutable `EditRequest { assembly snapshot, options, cache pointer, revision }`
  from the application thread; a worker runs the kit operation over that request and returns one
  `AssemblyEditResult`. The command resumes on the application thread and calls
  `BrepDocument::commitEdit(request, result)`, which refuses if the document's revision or source changed,
  validates the paired source/projection, pushes one undo snapshot, installs both halves under one new revision,
  records the transition and announces one change. The synchronous `deleteFaces()`/`offsetFace()` document
  helpers remain as direct compute+commit conveniences for tests and in-process callers.
- `DeleteFaceCommand` and `ModifyFaceCommand` declare `CommandFlags::LongRunning`, use the shared
  `beginOperationProgress()` / `workerStage()` / `runOnWorker()` / `installStage()` bridge and map a
  cancellation observed after the worker hop to `CommandStatus::Cancelled`. `BrepReloadDocumentCommand` already
  follows this bridge; its projection stage now forwards progress into `tessellateToAssembly()`.
- The kit keeps its existing `deleteFacesInAssembly` signature and adds a progress overload plus
  `offsetFaceInAssembly()`; adding functions does not change kit ABI 2u.

## Consequences

- Good: the progress bar and Cancel button work across read projection, edit re-projection and mesh extraction;
  a cancelled operation returns a value and leaves source, projection, history and dirty state unchanged
  (`G3`, `G4`, `G11`).
- Good: the document has one commit point and one revision guard; a stale background result can never overwrite a
  newer edit/undo/reload. Source stays immutable while the worker works, and unchanged bodies still reuse cache
  entries (`G10`, `G14`).
- Good: `brep` remains independent of appfw/Qt; progress is the base `ProgressRange` seam already used by
  `brepio` and `meshstudio::Kit`.
- Bad / cost: `brep` now depends on `vn::Progress` and the OCCT mesher progress adapter is private module glue
  beside `brepio`'s adapter; cache lookups take a lock. Progress inside a body's parallel extraction is coarse
  (phase steps) so no thread calls a scope concurrently; the mesher and body boundaries are fine-grained.
- Trigger (when to reopen): a measured need for percent-accurate extraction progress, an edit backend that grows
  long enough to need mid-operation cancellation, or contention on the document cache measured under concurrent
  projections.

## Evidence

- Design: `../design/brep-source.md` 2.5 / 2.6 / 3.7 / 5; `../design/brepstudio.md` 2.3 / 9.1;
  `../design/base-progress.md` 2.7.
- Surface: `src/base/brep/sdk/vine/brep/{Tessellation,Edit}.hpp`, `src/base/brep/src/{Tessellation,Edit}.cpp`,
  `src/apps/brepstudio/kit/sdk/brepstudio/kit/Editing.hpp`, `src/apps/brepstudio/kit/src/Edit.cpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/BrepDocument.hpp`,
  `src/apps/brepstudio/plugins/brepstudio/src/commands/DeleteFaceCommand.*` /
  `ModifyFaceCommand.*`.
- Tests: `BrepSourceTest.TessellationReportsProgressAndStopsOnCancellation`,
  `BrepSourceTest.DeleteFaceStopsOnCancellationWithoutMutation`,
  `BrepStudioKitTest.ReadBrepFileRefusesAStoppedRun`,
  `BrepStudioKitTest.DeleteFacesInAssemblyReportsProgressAndStopsOnCancellation`,
  `BrepStudioTest.DocumentEditRequestCommitRefusesStaleRevision`,
  `BrepStudioTest.DeleteFaceUndoRedoAndFrameCommandsDriveTheDocumentAndView`.
