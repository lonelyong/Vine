# meshstudio

> Current design and decisions: `../design/meshstudio.md`, `../design/meshstudio-editing.md`,
> `../design/meshstudio-reload.md`, `../design/base-progress.md`,
> `../decisions/ADR-2026-12-27-meshstudio-is-mesh-only.md`,
> `../decisions/ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`,
> `../decisions/ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`,
> `../decisions/ADR-2026-12-27-convert-is-format-conversion-not-processing.md`,
> `../decisions/ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`.

- **MeshStudio is mesh-only** (`ADR-2026-12-27-meshstudio-is-mesh-only.md`): the `mesh` document type registers only
  `vn::meshio` formats; STEP/IGES/BREP are BrepStudio's `brep` type through `brepio`. MeshStudio's kit and plugin
  link no `vn::Brep`/`vn::BrepIO`; `kit::loadModel()` returns `vn::io::Result<vn::sptr<vn::models::Model>>` and
  answers `IoError::Unsupported` for a B-rep suffix.
- **One document, one payload, one opener** (`ADR-2026-12-27-meshstudio-document-is-a-mesh-with-one-payload.md`):
  `MeshDocument` (`kTypeId = u8"mesh"`) owns one mutable `models::Model`; its types carry the `Mesh*` subject prefix
  (`MeshDocument`, `MeshScene`, `MeshSelection`, `MeshHighlight`, `MeshPickTool`, `MeshRenderView`, `MeshInfoPanel`,
  `MeshStructurePanel`, `MeshRead`, `MeshDocumentOpeners`, `MeshCommandSupport`). `MeshDocumentPayload`
  (`display_name` + `model`) is the kit SDK's one value for open, content and format hand-over; the plugin registers
  ONE opener (`openMeshDocumentPayload` -> `openMeshDocument`) and the meshio formats. The retired
  `MeshPayload`/`MeshFilePayload`/`LoadedModelPayload` types and `open_test_model` command are gone; test mesh
  fixtures live in `tests/test_gui/TestMeshData.hpp`.
- **Vocabulary is the model's own**: a node is a structural placement, an entry is one mesh + material, and a
  triangle is an entry-local ordinal. No "part" alias: selection domains are `Node`/`Triangle`
  (`SelectionDomain::Node`), the info panel counts `meshCount()` entries ("Meshes"), and the structure panel labels
  its rows "Node".
- The kit's binary contract is `MESHSTUDIO_KIT_ABI_VERSION` **7**: revision 2 was the `OperationContext`
  progress/cancellation seam, revision 3 replaced it with `vn::progress::ProgressRange`, revision 4 briefly returned
  a paired B-rep tessellation result, revision 5 removed MeshStudio's B-rep path, revision 6 drops
  `OperationResult::implemented`, renames `NormalsOptions` to `GenerateNormalsOptions`, makes in-place cancellation
  atomic and names the payload `MeshDocumentPayload`, and revision 7 moves `ConvertOptions` to `MeshFileOptions` and
  adds `simplifyFile()` / `generateNormalsFile()` while `convert()` stays format-only.
- **Strict operation contracts** (`ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`):
  `OperationResult` carries `ok`, `changed`, `message` (two-valued outcome, no placeholder third state); a no-op is
  `ok == true, changed == false` (simplify no-reduction, normals already matching) and cancellation is all-or-nothing
  (`generateNormals` stages computed normals before writing any back). `simplify`'s resolution search clamps its
  candidate grids to `[2, 4096]`, so a huge target still measures the finest legal grid instead of collapsing to
  resolution 2.
- The product reads UNCACHED: `kit::loadOptions()` sets `MeshLoader::Options::content_cache = false`. A hit answers
  the same mutable model the document edits in place, so a shared loader would hand a reload the edited model; and
  with the cache off the content fingerprint is skipped, so an open reads the file once instead of twice
  (`meshstudio.md` 2.18 / `N13`).
- The plugin's open chain: `MeshRead.hpp` owns "a mesh file becomes a viewer model" (`readMeshFile()` plus the one
  acceptance rule `prepareModelForViewer()`: at least one entry drawing triangles through `Mesh::triangleCount()`
  (so `QuadMesh`/`MixedMesh` pass), smooth normals where missing, and the `kLoaderShare` 0.9/0.1 split) and the one
  format-read packaging `readMeshFormatPayload()`. `MeshDocumentOpeners.hpp` owns the ONE document door
  `openMeshDocument(display_name, model)` applied by the payload opener; `singleMeshModel()` wraps a memory mesh into
  the one-node model shape. The framework records a format-opened document's `DocumentSource` in
  `DocumentManager::openFormatPayload()`, not the opener.
- `meshio::MeshLoader` reports REAL byte-level read progress and honours cancellation through the same
  `ProgressRange`: an assimp `IOSystem` proxy counts read bytes against the main file's size and checks the stop
  before each 256 KiB slice (assimp's own `ProgressHandler` only fires for importers that call it - OBJ does, STL
  and the rest do not), and the build checks it per mesh and per 64 Ki items of a channel, answering null rather
  than a partial model. A stopped read answers `IoError::Cancelled` and caches nothing. Current design:
  `meshstudio.md` 2.16 / 2.17.
- The open flow's COMMAND half is the shell's `open_document`: it resolves the source's readable format through the
  appfw file flow (`DocumentFileFlow`), runs that format's `read` on a worker and installs the payload through
  `openFormatPayload(reader, ...)` + `setCurrent()`; `reload_document` resolves the same reader and runs the same
  `read` + `adoptSourceModel()` (`meshstudio.md` 2.17).
- An in-place edit's ANSWER has one home: `commitMeshEdit()` (`commands/MeshCommandSupport.hpp`) reads
  `kit::OperationResult` as the command result (refusal -> `Failed`, `ok` with nothing done -> `Success` carrying the
  kit's message, changed -> `Success` after ONE announcement). The default announcement is
  `MeshDocument::commitChange()`; `delete_triangles` and `generate_normals` use it directly, while `simplify` (the
  install band opens BEFORE the commit) and `merge` (the produced node is selected AFTER the rebuild) pass their
  own `announce`. The same header owns `targetMeshDocument()`, `targetMeshView()` and the standard
  `noMeshDocument()` refusal, so command bodies do not repeat target casts or the missing-document result
  (`meshstudio.md` 2.5 / 2.22 / T29).
- **A launched file is opened by `open_document`, after the boot**: `MeshStudioPlugin::subscribeLaunchedFiles()`
  connects to `Application::bootFinished()` (`load()` calls it only inside its `Widgets` branch and the helper does
  not re-ask that capability), and the handler starts `openLaunchedFiles()` (`LaunchedFiles.hpp`, header-only so
  `test_gui` drives it): one awaited
  `executeCommandAsync("open_document", {type = "mesh", input = sourceText(fileSource(path))})` per path in
  command-line order, each answer shown through `presentCommandResult()`. A failed file continues, a `Cancelled`
  run stops the sequence, and the last file that opened is current. The point is the command's worker read,
  progress bar, cancel and history - there is no second reader (`meshstudio.md` 2.19 / F17).
- The arguments come from `appfw::gui::parseGuiInvocation()` (`QCoreApplication::arguments()`, not `argv()`);
  the CLI host must not use them, because `meshstudio-cli open_document ...` would open the file twice.
- MeshStudio's standalone file actions are `convert` (format/encoding only), `simplify` (`--ratio`) and
  `generate-normals` (`--mode`), sharing `apps::meshFileParameters/Outputs/Values/ArgumentProblem/Success` from
  `vine/apps/CliMeshFile.hpp`; `--simplify`/`--normals` are NOT options of `convert`. `convert`'s format rule is
  `kit::resolveFormat()` (option, else the output extension), and every action's success result declares `output` and
  `format`. `--encoding text` for a format whose `MeshFormatInfo::has_encoding` is false is `InvalidArguments`,
  refused before any work. `<action> --result-format json` (or any later position after the action) prints one document
  `{schema,status,message,outputs}`.
  `convert()`/`simplifyFile()`/`generateNormalsFile()` each own their progress/cancellation boundary; `--quiet` and
  machine result mode mute progress (`meshstudio.md` 2.4 / 2.7 / F6 / C4).
- A conversion the caller stops writes NO file: `kit::convert()` reads the stop from the `ProgressScope` it opened
  over the caller's range (never from a step's message, per ADR-2026-12-05 `D14`) and answers not-ok, and the command
  maps its own `context->isCancelled()` to `Cancelled` (exit 130) before the failure mapping. The processing file
  helpers share the same postcondition: `MeshOperationsTest.CancellingASimplificationFileJobWritesNothing` covers the
  stop inside the operation band (`meshstudio.md` C16 / T32).
- **Plugin layering (2026-12-27)**: `MeshSelection` owns the headless `Node`/`Triangle` selection state (active
  `SelectionDomain`, node index, `SelectionSet<TriangleRef>`) and composes
  `appfw::SelectionDomainState`/`SelectionMode`/`SelectionChange`; `MeshPickTool` owns click/key routing;
  `MeshScene` builds one generic scene root from `graphics::sceneFromModel()`, its node table and
  `{geometry, node, entry}` placements and applies the neutral material; `MeshHighlight` owns node material
  bindings, triangle overlays and restore; `MeshRenderView` is the thin adapter wiring render control/lifecycle
  and emitting public signals. No Qt or graphics dependency enters `MeshSelection`.
- **Selected export (2026-12-26; mesh-only scope)**: `export --scope selected` maps the view selection to
  `models::ModelSubset` (`models-subset.md`): selected node subtree or selected triangles; empty selection is
  `NotApplicable`. The derived model is temporary and never installed into the document. B-rep face export belongs to
  BrepStudio.
- **B-rep selection/display is gone from MeshStudio**: the former `ModelDisplay`/`ModelElements` modules, face/edge
  domains, the split face/edge scene, `Ctrl+A` element select-all and the `brep::TopologyMap` pairing were removed
  with the B-rep path (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). BrepStudio owns B-rep display/selection
  (`brepstudio.md` 2.4, `brep-source.md` 2.4-2.6).
- **OCCT runtime on Linux** (BrepStudio / `brep`/`brepio` binaries, not MeshStudio): `vn_link_opencascade` appends
  `VN_OCCT_LIBRARY_DIR` to the backend targets' `INSTALL_RPATH` and adds `-Wl,--disable-new-dtags` (inherited
  `DT_RPATH`). The switch is load-bearing: the OCCT `.so` files carry no RUNPATH, so plain `DT_RUNPATH` leaves
  `libTKShHealingd.so.8.0` and `libTKG3dd.so.8.0` unresolved when running a linked product binary;
  `CMAKE_BUILD_WITH_INSTALL_RPATH` is ON, so one property covers both trees. Do not copy the OCCT `.so` files into
  `build/lib`.
