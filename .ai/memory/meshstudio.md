# meshstudio

> Current design and decisions: `../design/meshstudio.md`, `../design/base-progress.md`,
> `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`.

- The kit's binary contract is `MESHSTUDIO_KIT_ABI_VERSION` **3**: revision 2 was the `OperationContext`
  progress/cancellation seam, revision 3 replaced that context with `vn::progress::ProgressRange` (passed by value,
  consumed by the call; the callee opens its own `ProgressScope`).
- The plugin's open chain: `ModelRead.hpp` owns "a file becomes a viewer model" (`readModelFile()` plus the one
  acceptance rule `prepareModelForViewer()`: at least one triangle entry, smooth normals where missing, and the
  `kLoaderShare` 0.9/0.1 split); `MeshFileOpener.hpp` owns the three document doors and re-applies that rule at each,
  so a payload producer cannot bypass it. Commands include `ModelRead.hpp`, not the opener header.
- `meshio::MeshLoader` reports REAL byte-level read progress and honours cancellation through the same
  `ProgressRange`: an assimp `IOSystem` proxy counts read bytes against the main file's size and checks the stop
  before each 256 KiB slice (assimp's own `ProgressHandler` only fires for importers that call it - OBJ does, STL
  and the rest do not), and the build checks it per mesh and per 64 Ki items of a channel, answering null rather
  than a partial model. A stopped read answers the new `IoError::Cancelled` and caches nothing. Current design:
  `../design/meshstudio.md` 2.16 / 2.17.
