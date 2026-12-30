# loaders/ layer module index

> meshio / brepio are covered here; `imageio` is in `.ai/memory/imageio.md`.
> Current design: `../design/meshio-brepio-design.md`.

## Three-layer structure and invariants

```
base/*        ← data/algorithms (geometry holds Mesh/BrepShape, imaging holds Image)
loaders/*     ← third-party libraries read data out of files and write it back
```

**Invariant**: the data modules (`geometry` / `imaging`) **depend on no third-party library**; third-party
libraries live only under `loaders/`, linked `PRIVATE` and statically baked into each DLL. Consumers
therefore never see them and are never forced to build them.

## Public surface (redesigned 2026-10-27)

- The two modules have the same shape: a `MeshFormat` / `BrepFormat` enum + `formatFromPath()` /
  `formatName()` (meshio also has `formatInfo()`); reads return `vn::io::Result<T>`, writes return
  `vn::io::IoError`; the classes are only `Loader` (options + cache) and `Exporter` (options).
- **The format table is the only vocabulary**: `supportedExtensions()` is generated from the enum; an
  extension outside the table makes `load()` return `Unsupported` directly (assimp's registry is no longer
  passed through; `.3ds`/`.x`/`.x3d` need a row in the table). `exportAs` no longer takes a writer name
  (`objnomtl`/`collada`/`gltf2` are all folded into the enum).
- **No singleton**: `defaultInstance()` is gone; options are given at construction and read-only, the cache
  belongs to the instance and is **not thread-safe**.
- meshio has six export entries: `exportAs(mesh|model, format, path|stream)` + `createSource(mesh|model, format)`.
  - Flattening Model → STL/PLY is done by **assimp's exporter registration** (`stl`/`ply` force
    `aiProcess_PreTransformVertices` and copy the scene first); the OBJ exporter accumulates the node
    matrices itself while writing vertices. We only build a faithful aiScene; **do not flatten again on our
    side**.
  - A format with `streamable == false` (`.gltf` needs its `<file>.data` buffer companion, `.3mf` goes through a path)
    returns `Unsupported` for a stream/source target; OBJ Model → stream drops the `.mtl` and keeps geometry and names.
  - Non-binary glTF appends `.data` to the main file's name (`model.gltf` + `model.gltf.data`) by renaming
    assimp's `<prefix>.bin` and rewriting only `buffers[].uri`; never string-replace the basename globally, because a
    node, mesh or material name can equal it. The new URI is percent-encoded; `CountingIOSystem::Open()` falls back to
    a percent-decoded path when the literal sibling is absent.
  - Names cross assimp's fixed `aiString` (1023 bytes max) through `setAiString()`, which truncates on a UTF-8
    code-point boundary; a byte cut would write invalid UTF-8 into glTF JSON or XML (test
    `MeshIoTest.LongUtf8NamesAreTruncatedOnCodePointBoundaries`).
- `MeshSource` and `BinStlSource` / `AsciiStlSource` / `ObjSource` are gone: `createSource()` is the only lazy
  entry, its content is produced by `exportAs(stream)` (**the whole thing in memory**, generated on first
  pull, `rewind()` replays it).
- `vn_link_opencascade()` options: `BOOLEANS` adds `TKBO`/`TKBool`; `FACE_EDIT` (used by `brep` for `offsetFace()`) adds
  `TKFeat`/`TKShHealing` plus their boolean dependencies; `XCAF` adds the STEP product-structure modules. All stay
  PRIVATE to the opting target. `brep` also links `vn::Progress` PUBLIC for its progress-aware runtime entries.
- brepio: `find_package(OpenCASCADE CONFIG QUIET)` links optionally (PRIVATE: `TKDESTEP` `TKDEIGES` `TKXSBase` `TKBRep`
- **brepio depends on `vn::Brep` (PUBLIC) for `Assembly`**, and its XCAF assembly reader needs
  `vn_link_opencascade(... XCAF)` (`TKXCAF` `TKCAF` `TKLCAF` `TKCDF`, all PRIVATE). The read creates/transfers/closes
  one `XCAFApp_Application` document per call with auto-naming disabled, maps XCAF labels/components/names/locations
  into `brep::Assembly`, and splits a compound's top-level solids/shells into bodies under one shared part.
  `BrepLoader::loadAssembly()` caches immutable source snapshots separately from the shape cache; `clearCache()`
  clears both. The XCAF reader maps labels/components/references to stable-id shared `AssemblyDefinition`/`Part`
  objects and `Occurrence`s (`PartId`/`AssemblyId` targets); repeated subassembly labels stay one shared definition
  (no source expansion), and cycles refuse the read. STEP/IGES streams still use OCCT's stream rules (IGES stream read
  fails in OCCT 8).
  `TKTopAlgo` `TKernel` `TKMath`) and defines `VN_BREPIO_HAS_OCCT` only when found; in a build without it
  `supportedExtensions()` is empty, reads and writes return `Unsupported`, and `formatFromPath()` still answers.
  OCCT 8's stream read is `ReadStream(fileName, stream)` (no single-argument form); the path entry goes through
  `ReadFile`; `BRepTools`' Read/Write return `void`; `BRepBuilderAPI_*::Shape()` is **non-const**, so a constructor
  cannot be declared const.
- **XCAF names are UTF-16**: `XcafAssemblyReader::nameOfLabel()` converts `TDataStd_Name` with
  `String::fromUtf16` (surrogate pairs preserved), and `BrepExporter::setLabelName()` converts UTF-8 back to UTF-16;
  STEP `ReadCodePage` is UTF-8, so Chinese and non-BMP names round-trip through `exportAssembly()`/`loadAssembly()`
  (`AssemblyLoadTest.StepAssemblyExportPreservesUtf8Names`), and `\X2\` directives from other CAD tools decode
  (`AssemblyLoadTest.StepAssemblyReadDecodesUnicodeControlDirectives`). `BrepStudio` keeps node names UTF-8 into
  display/export; derived per-part material names keep valid UTF-8 text and replace unsafe ASCII bytes with `_`
  (`外壳 α` -> `part_1_外壳_α`).
- **STEP read modes**: both STEP entries use `stepReadParameters()` (`ReadTessellated=OnNoBRep`, UTF-8,
  `ReadSubshapeNames=false`); the helper initializes OCCT's STEP controllers (`STEPControl_Controller::Init()`,
  `STEPCAFControl_Controller::Init()`) before `DESTEP_Parameters::InitFromStatic()`, because an `Interface_Static`
  name no controller has registered answers 0 - a fresh process' first STEP read otherwise got a zeroed parameter
  set and an empty compound (`.ai/bugs/brepio-first-step-read-zeroed-statics.md`); the XCAF assembly reader disables
  the unused color/layer/props/metadata/GDT/material/view/SHUO/product-metadata passes (`STEPCAFControl_Reader`
  defaults metadata/GDT/material/view to on). The assembly STEP writer mirrors that: `STEPCAFControl_Writer`
  defaults every optional pass on, so `writeAssemblyStream()` leaves only `NameMode` on and disables
  color/layer/props/metadata/SHUO/GD&T/material/visual-material because the source snapshot carries only shapes,
  names and transforms. OCCT's
  single-file parse (`StepFile_Read`) and transfer are single-threaded; separate `STEPControl_Reader`/stream pairs
  can run in parallel after controller init (OCCT test `OCC33657_ParallelReadersFromStream`), while XCAF document
  work is serialized by `XcafDocumentScope`. `IMeshTools_Parameters::InParallel` is already enabled by tessellation.
- **OCCT 8.0.2 BRepMesh leaves uninitialized `Poly_Triangulation` node slots (2026-12-29)**: a huge STEP model
  (`整车.stp`) crashed brepstudio's open (`Camera: the eye and the target must differ`) because a handful of faces
  got garbage node points (zeros to `RealLast`) with triangles naming them; one such point made the scene bound
  huge. The model itself sits near the origin (FreeCAD AABB `(-16, -951.8, -12)..(5279.75, 951.8, 2193.2)` mm; all
  25,789,499 `CARTESIAN_POINT` entities finite, max |coordinate| 5279.75; all 1,214,988 rational B-spline weights in
  `[0.245, 1.256]`; 77,725 `ADVANCED_FACE` in 1905 bodies across two top-level shapes), so the huge extent is the
  garbage slots, not a far-from-origin model. `BRepMesh_BaseMeshAlgo::collectTriangles()` pre-binds frontier/fixed nodes with identity ids while assigning
  free nodes compact ids, so collisions leave holes. `src/base/brep/src/FaceSanitizer.hpp`
  (`detail::sanitizeFaceTriangulation`, called once per face in the chunk sizing pass before bounds with a task-local
  reusable validity scratch, and once in `extractFaceInto` for the direct mesh path; chunk fill trusts the sanitized
  triangulation and writes directly into the pre-sized chunk arrays, failing the body on a planned/actual count
  mismatch) validates nodes against the face geometry box and surface (2 x deflection + size floor) and repairs in
  place keeping node and triangle counts; tests `Tessellation.anUninitializedTriangulationNodeIsRepairedWithoutChangingCounts`,
  `Tessellation.aTriangulationNamingANodeOutsideItsListIsRepaired`,
  `Tessellation.MeshedFacesSanitizeOnceWithReusedTaskScratch`,
  `Tessellation.DirectFillWritesAtPlacementOffsetsAndRejectsCountMismatch` and
  `Tessellation.MalformedAndNormalTriangulationsMatchAcrossDirectAndChunkPaths` (`tests/test_brep`). A trimmed scan of the model
  (3223 bodies, 270k faces, STEPControl_Reader subprocess per batch) found ~46 corrupt faces per full mesh run,
  clustered on a few repeated body definitions (`b183..b199`, `b304..b310`). Read/scene/build logging checks the
  bounds at each hop: `brepstudio: read '<name>' ... bounds ...` (BrepRead.hpp `logBrepReadSummary`),
  `brepstudio: scene '<name>': ... bounds ...` and `brepstudio: view fitted: eye/target` (BrepRenderView.hpp), and
  the engine warns `engine.shadow.bounds_implausible` with the numbers before the light camera throws.
- **How `BrepLoader` reports progress**: `XSControl_Reader::ReadFile` / `ReadStream` take no progress range, so a
  STEP parse reports its `kParseShare` (0.15) by the bytes OCCT's scanner pulls through the `std::istream` it is
  handed (`CountingStreamBuf` wraps the stream buffer with a 64 KiB get area: a refill reports its bytes, and
  consumption from the get area costs no progress step or cancellation check).
  The wrapper is installed for every STEP parse, known length or 0: when the length is unknown the bytes do not
  advance the stage (the share still reports as one step when `ReadStream` returns), but cancellation is checked on
  every refill either way. It checks `ProgressScope::isCancelled()` on each refill (at most 64 KiB of input between
  checks) and ends the stream there, so a stop inside a STEP parse stops reading at the next refill; OCCT then logs a
  truncated-stream parse diagnostic through its default messenger before the loader answers `Cancelled`.
  An assembly read reserves `kAssemblyConversionShare` (0.10) for converting XCAF labels/body shapes into
  `brep::Assembly` values: STEP/IGES use parse 0.15, transfer 0.75, conversion 0.10; BREP uses shape read 0.90,
  conversion 0.10. Conversion walks the product graph into a `PendingAssembly` first, releases the XCAF document and
  its lock, then materializes one `Body`/`Topology` per body on the process-wide thread pool (serial for one body),
  reporting one step per completed body and draining queued tasks on cancellation; a single body's topology build is
  not cancellable inside `makeBody()`.
  For the path entry the loader opens the `std::ifstream` itself (from `std::filesystem::path`, so a non-ASCII path
  needs no UTF-8 trick) and calls `ReadStream`. IGES has no `ReadStream` in OCCT 8.0's `IGESSelect_WorkLibrary`, so
  its parse stays `ReadFile` with one stated step and a stop inside it lands when the read returns. A BREP read has no
  translation phase: `BRepTools::Read(..., Message_ProgressRange)` reports its own read through the `OcctProgress`
  adapter's range. `OcctProgress` bridges `Message_ProgressIndicator` to a `ProgressScope`: `Show()` forwards
  `GetPosition()` deltas, `UserBreak()` answers the range's cancellation, and a break leaves `OneShape()` null/partial
  (check `isCancelled()` after `TransferRoots`, before wrapping or caching). Measured on a 112 MB STEP: parse 7.7 s,
  translation 48.3 s with ~177k `Show` calls; a stop at 50 % returned in 24 s.
- **XCAF documents serialize**: `XcafDocumentScope` (private `XcafSupport.hpp`) holds one process-local mutex from
  `XCAFApp_Application::NewDocument()` through close, with `XCAFDoc_ShapeTool::AutoNaming()` disabled for the
  lifetime; the XCAF application and auto-naming switch are process-wide, so dedicated loader instances cannot run
  XCAF reads/writes concurrently with each other. The lock covers parse, transfer and label-graph extraction only;
  body topology materialization runs after release on copied shape handles. The stream entry moves its drained bytes
  into the parsing `istringstream` for both solid and assembly loads.
- **Two `vn_link_opencascade` traps (fixed 2026-11-04)**: vcpkg's `OpenCASCADEConfig.cmake` only sets variables
  (`OpenCASCADE_INCLUDE_DIR` / `OpenCASCADE_LIBRARY_DIR` / `OpenCASCADE_BINARY_DIR`), and the directory-scoped
  effect and imported targets belong only to **the directory that ran find_package**, while
  `VineOpenCASCADE.cmake` has `include_guard(GLOBAL)` and runs once ⇒ the second module (`brepio`) got no
  include path and reported `BRepTools.hxx` not found. All three directories are now promoted to cache
  variables and attached to the target by `vn_link_opencascade`; `TK*.dll` is also copied to the output
  directory POST_BUILD (vcpkg's applocal only runs when configuring with its toolchain). A `check_translations`
  failure only means this machine has no `lupdate`; it is unrelated to the code.
- `BrepShape` holds a `std::shared_ptr<const TopoDS_Shape>`: `setShape()` takes ownership and `shape()` borrows.
- imageio (`src/loaders/imageio`): **stateless free functions** (`decodeImage` / `loadImage` / `encodeImage` /
  `saveImage`), reads as `Result` and writes as `IoError`, the same vocabulary as the two modules above;
  capabilities come from one `ImageFormatInfo` table (`formatInfo()` / `supportedExtensions()` both read it;
  JPEG is read-only = `can_write == false`). **There are no Loader/Exporter classes**: no options and no cache,
  so copying the shape would only add a lifetime layer (`D1` in `../design/imageio-design.md`). stb stays
  PRIVATE and the public surface gains only `IOBase` (`Result` / `IoError`).

## Current state and traps

- **Trace read stages**: at trace level `brepio` logs `read start` / `parse done` / `transfer done` markers (plus
  `extract` and `convert` for assembly reads and `BREP read`/`BREP assembly convert`); `brepstudio::kit` logs file
  read start/done, tessellation start/done and complete; the shell's `open_document` logs start, read start/done,
  install start and finished. The logger timestamp is the clock - stage durations are not computed in code.
- **A new `src/**/*.cpp` needs `cmake -S . -B build`** (`vn_add_library`'s glob has no `CONFIGURE_DEPENDS`);
  a new test `.cpp` uses `CONFIGURE_DEPENDS` and takes effect automatically.
- The path entry reads the file twice (once for the fingerprint, once to parse; above 1 MiB the fingerprint only
  samples regions, at most 704 KiB); the stream entry first `drain`s the stream into bytes (reserving what
  `in_avail()` exposes), so it hits the same cache as the path entry. Path and `createSource()` exports move the
  string out of the `ostringstream` buffer instead of copying it.
- Failure classification is exactly those four: `Unsupported` (extension outside the table / no backend /
  non-streamable target), `NotFound`, `IoFailure`, `InvalidData`; `Result`'s `*` / `->` are UB on failure, so
  check `ok()` first.
- Two assimp post-process lists: `loadMerged()` carries `aiProcess_PreTransformVertices`, `load()` **must
  never** carry it (it deletes the node graph).
- **No vertex welding**: `aiProcess_JoinIdenticalVertices` is in neither post-process list and has no switch.
  A CAD-exported part has its own vertices per face (per-face colour + per-face normal), so coincident corners
  are never equal and welding cannot merge anything anyway — all that is left is the cost of "one hash-table
  entry per corner": a 1.8 GB / 37.7M-triangle STL (113M corners) with it on was OOM-killed at 31 GB, while
  without welding it read in 12.5 GiB / 77 s. The cost is that the triangle soup keeps 3 corners per triangle;
  the reading stays the same. Normals are still filled in by `aiProcess_GenNormals` (next bullet).
- Normals: both lists carry `aiProcess_GenNormals` (it fills only a missing channel and never overwrites what
  the file gives); the cost is that per-face normals split vertices (`JoinIdenticalVertices` therefore merges
  less), and the gain is that "the file gave no normals" never yields a mesh without normals.
- **Normals the file states are not rewritten**: `aiProcess_FixInfacingNormals`, like welding, is in neither
  list and has no switch — it heuristically decides "this bunch of normals points inward" and flips it, which
  replaces the file's fact with a guess; if the file points inward, hand it over pointing inward and let
  whoever needs otherwise detect it. Both excluded passes stay as comments at the end of the lists
  (`MeshLoader.cpp`'s `kLoadFlags` / `kModelFlags`), so reading the list shows why.
- Matrices: assimp's `aiMatrix4x4` and `vn::math::Matrix4x4` both use the column-vector convention with the
  translation in the 4th column, so the 16 elements correspond directly and are **not transposed**.
- The material type is chosen by assimp's generic keys: `$mat.metallicFactor|roughnessFactor` → `PbrMaterial`;
  `$mat.opacity < 1` also → Pbr (only it can hold transparency); `$clr.specular`/`$mat.shininess` →
  `PhongMaterial`; only `$clr.diffuse` → `ColorMaterial`.
- **A default material the importer invented is not a material**: `AI_DEFAULT_MATERIAL_NAME` (used by assimp
  for STL; white diffuse + **white specular**) and PLY's unnamed fabricated default (white ambient/diffuse/
  specular + Gouraud + two-sided, exactly five properties) answer empty in `makeMaterial()` — otherwise the
  specular folds into metallic 1, and `builtin_forward.frag` multiplies the ambient term by `base * (1 - metallic)`,
  so the model is all black in a scene without an environment map (visible only when selected, which swaps in the
  highlight material). A file that really wrote `Kd 0 0 0` still yields a black model; that is the author's
  intent.
- robotics/io has its own `StlMeshSource` (it does not link assimp; see `MeshBin.hpp`), deliberately
  duplicating meshio's write: merging would put assimp on robotics for one STL writer.
- An iobase trap (a real defect, fixed): libzip does not support seeking in **compressed** entries, and one
  refused seek poisons the reader — `zip_file_is_seekable()` branches, and an unseekable entry is reopened
  with `zip_fopen_index` (see `../design/iobase-vfs-design.md`).
- **OCCT runtime deployment belongs to `vn_link_opencascade` (2026-12-25)**: Windows copies the OCCT runtime
  closure next to the backend targets through `cmake/VineDeployOCCT.cmake` (POST_BUILD), choosing the directory by
  `$<CONFIG>`: `VN_OCCT_RUNTIME_DIR_DEBUG` (`<prefix>/debug/bin` when present) for Debug, `VN_OCCT_RUNTIME_DIR_RELEASE`
  (`OpenCASCADE_BINARY_DIR`) otherwise. The closure is `TK*.dll` plus, when `OpenCASCADE_WITH_FREETYPE`, FreeType's
  runtime closure beside them, probed in both spellings (`freetype`/`freetyped`, `libpng16`/`libpng16d`, `z`/`zd`,
  `bz2`/`bz2d`, `brotlidec`, `brotlicommon`). `TK*.dll` alone is not enough: `TKService.dll` (reached through
  `TKXCAF`, behind `TKDESTEP` / `TKDEIGES`) imports the FreeType DLL, so `LoadLibrary` fails with error 126, and
  because discovery read the metadata blob without mapping the module the first symptom is the *plugin* refusing to
  load (the brepstudio product plugin, whose kit links `vn::BrepIO`). The per-configuration choice is
  load-bearing: copying the Release DLLs into a Debug output directory loads a Release OCCT into a Debug-CRT
  process, and memory an OCCT DLL allocates for a member whose destructor is inline in an OCCT header
  (`Poly_Connect` -> `NCollection_PackedMap::Clear`) is freed through the wrong CRT heap - the debug CRT stops with
  `STATUS_BREAKPOINT` in `free_dbg` on the first `operator delete` (crashed a Debug product binary in
  `Tessellation.cpp:149`). A build pointing `OpenCASCADE_DIR` at an installed tree gets no
  vcpkg applocal step. Unix appends
  `VN_OCCT_LIBRARY_DIR` to the backend targets' `INSTALL_RPATH` with
  `-Wl,--disable-new-dtags`. The old-dtags switch is load-bearing: the OCCT `.so` files carry no RUNPATH of their
  own, so plain `DT_RUNPATH` resolves only their direct dependencies and `ldd build/bin/brepstudio` still reports
  `libTKShHealingd.so.8.0` / `libTKG3dd.so.8.0` missing; `DT_RPATH` is inherited down the loader chain and finds
  them. `CMAKE_BUILD_WITH_INSTALL_RPATH` is ON, so the install-tree RPATH is the build-tree RPATH too. Do not copy
  the `.so` files into `build/lib` / `build/bin`.
- **Manifest mode and the global install cannot be combined**: the manifest was renamed `_vcpkg.json` (CMake /
  vcpkg only recognise `vcpkg.json`, so renaming it turns manifest mode off), and the dependency declarations
  stay inside for CI; the machine uses `CMAKE_TOOLCHAIN_FILE=R:/vcpkg/scripts/buildsystems/vcpkg.cmake`, written
  directly in `.vscode/settings.json`'s `cmake.configureSettings` → classic mode, using the global install under
  `VCPKG_INSTALLED_DIR` (default `R:/vcpkg/installed`). With FetchContent still ON (`VN_USE_FETCHCONTENT` defaults
  to ON), the toolchain only supplies the find_package-based dependencies (OpenCASCADE, glslang, Vulkan); the
  zlib it installs would otherwise collide with the fetched zlib, which is why `vn_provide_zlib()` publishes a
  GLOBAL `ZLIB::ZLIB` at the top level before the OpenCASCADE probe (see `cmake/VineZlib.cmake`). The fetched
  `zlibstatic` is linked into shared libraries (IOBase, MeshIO), so `VineZlib.cmake` marks it
  `POSITION_INDEPENDENT_CODE ON`; without that the link fails with `R_X86_64_PC32 ... recompile with -fPIC`.
  Why it cannot be called `vcpkg.json` again: it would re-resolve against `builtin-baseline` (opencascade
  resolves to 8.0.1#0) while the global install is 8.0.0#0; `overrides` can pin 8.0.0 back, but the dependency
  chain (`freetype` `libpng` `zlib` `brotli` `bzip2` `opengl*` `egl-registry` `vcpkg-cmake*`) is all newer in
  the current baseline → still a rebuild, and the rebuild also needs vcpkg to download CMake 4.4.3 itself (SSL
  does not work on this machine); and manifest mode **deletes every undeclared package** in
  `VCPKG_INSTALLED_DIR` (measured: it listed hundreds of "will be removed" for boost/opencv/pcl).
- **OCCT readers take UTF-8 path bytes on Windows** (`OSD_OpenStream` decodes `const char*` as UTF-8), so `BrepLoader`
  hands them `path.u8string()` bytes (`readerPath()`), never `path.string()` (the ANSI code page): the latter makes a
  Chinese-named STEP fail as `InvalidData` in ~0.5 s (fixed 2026-12-25; `BrepIoTest.ReadsAndWritesANonAsciiPath`).
- **To do**: `.3ds`/`.x`/`.x3d` are not in the table; PLY has no native per-record write (both go through
  assimp's whole-image write).

## Historical record — 2026-09-12 modelio split / 2026-09-28 three content sources

- `modelio` was split into `meshio` (bound to assimp) and `brepio` (zero third-party dependencies at the time).
  Size evidence: `libviMeshIOd.so` 87.8 MB vs `libviBrepIOd.so` 708 KB.
- The 2026-09-28 `MeshSource` / `BinStlSource` / `AsciiStlSource` / `ObjSource` family
  (`sdk/vine/meshio/MeshSource.hpp`) let an in-package write avoid a temporary file; on 2026-10-27 it was
  folded into `MeshExporter::createSource()` and those classes left the SDK.
- Their choices still hold: every source is "generated on pull" and uses `DataSource` rather than a custom
  `streambuf`; a fixed layout can report its length and a text layout reports `kUnknownSize`; a modified mesh
  is refused (revision comparison).
