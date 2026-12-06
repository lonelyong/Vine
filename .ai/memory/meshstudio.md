# meshstudio

> Current design and decisions: `../design/meshstudio.md`, `../design/base-progress.md`,
> `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`.

- The kit's binary contract is `MESHSTUDIO_KIT_ABI_VERSION` **3**: revision 2 was the `OperationContext`
  progress/cancellation seam, revision 3 replaced that context with `vn::progress::ProgressRange` (passed by value,
  consumed by the call; the callee opens its own `ProgressScope`).
- `meshio::MeshLoader` now reports REAL byte-level read progress and honours cancellation through the same
  `ProgressRange`: an assimp `IOSystem` proxy counts read bytes against the main file's size and a
  `ProgressHandler` aborts the parse. A stopped read answers the new `IoError::Cancelled`. Current design:
  `../design/meshstudio.md` 2.16 / 2.17.
