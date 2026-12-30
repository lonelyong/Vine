# meshio / brepio - the public face of shape I/O

> **Status**: current (the public face is implemented as described here; the OCCT backend is still missing, see 9.2)
> **Last verified**: 2026-12-30
> **Scope**: the public API of `src/loaders/meshio` and `src/loaders/brepio`: the format vocabulary, the loaders, the
> exporters, failure and caching.
> Excludes the geometry data itself (see `graphics-geometry.md`) and the definition of VFS / Stream (see
> `iobase-vfs-design.md`).
> **Sources**: the `sdk/` headers of both modules, `tests/test_meshio`, `tests/test_brepio`.
> **Backlog**: gaps in 9.2; the implementation list in 9.3.

## 1. Overview

### 1.1 Problem and background

The four classes came over from VMR. After the move, five structural problems surfaced, all on the public face and
none inside the implementation:

1. **Two format vocabularies.** Reading goes by extension (the assimp registry) while writing goes by writer name
   (`objnomtl`, `collada`, `gltf2`): `"dae"` is rejected, `collada` is accepted; `isSupportedFormat("a.3ds")` is true,
   yet that format appears in no writable declaration.
2. **Three failure channels.** `load` is `T* + IoError*` out-parameters, `exportAs` throws, and `createSource` defers the
   failure to `DataSource::error()`: a caller has to remember three conventions at once.
3. **One concept, five implementations.** "mesh → bytes" exists five times: `BinStlSource`, `AsciiStlSource`,
   `ObjSource` (meshio) and `StlMeshSource`, `MeshBinSource` (robotics/io); the three in meshio have no consumer outside
   the tests.
4. **State hidden in a singleton.** `defaultInstance()` returns a shared instance: its options are mutable and its cache
   is not thread-safe; both real consumers (`meshstudio`, `urdf2vine`) already switched to local instances and wrote
   the reason in a comment.
5. **brepio is half-finished.** The abstract `BrepExporter` has no implementer (it serves a test double only),
   `BrepLoader::Options` is a placeholder `char` plus three accessors, and `BrepShape` does not hold the shape it loaded
   (a raw pointer plus external ownership, `G10`).

### 1.2 Goals

- One vocabulary: a format is an enum, the capability comes from one table, and reading, writing and the file chooser
  all take it from there.
- One entry-point set: reading the headers is enough to know what is possible; there are no overloads that exist just
  for symmetry.
- Failure is a value: a read returns `vn::io::Result<T>`, a write returns `vn::io::IoError`.
- Delete the classes and methods without a consumer (`G8`), and keep what consumers actually need (read, write, cache,
  in-package writing).

### 1.3 Non-goals

- This stage does not implement the OCCT read/write details, only the "no backend" semantics and the build switch; no
  second B-rep backend is introduced.
- No native record-by-record writer for PLY / glTF: what assimp can write is left to assimp.
- No change to the data shape of `geom::spatial::Mesh` / `geom::spatial::Model`, only to the ownership of
  `BrepShape`.
- No merging of robotics/io's own STL source (see `D5`).
- No plugin format registration: `meshio` is the library of its built-in formats; a plugin adds a format through the
  document model's format registry (`appfw-document-model.md` 2.12).

### 1.4 Conclusion in one sentence

**A format is an enum and the capability is one table; reads go through `Result` and writes through `IoError`; both
modules share one shape: `Loader` (options + cache) and `Exporter` (options) - four classes and six free functions.**

## 2. Design Points

### 2.1 A format is a type, not a string

- **What**: the `MeshFormat` / `BrepFormat` enums; the free functions `formatFromPath()` / `formatName()` /
  `formatInfo()`; meshio's `allFormats()`, the table's own list; and `supportedExtensions()` generated from the table.
- **Why**: `G1`, `G4` - it removes the two traps `dae`/`collada` and `obj`/`objnomtl`; "can it stream" turns from a
  run-time exception into a boolean in the table; and it uses the same vocabulary as imageio's `formatFromPath()`
  (`G6`). `allFormats()` closes the last way to hold a second copy of the vocabulary: a caller that OFFERS formats (a
  file picker, a `--format` choice) used to range the enum and name its last enumerator, which silently stopped at the
  enumerator that happened to be last when it was written. The list exists in meshio because a consumer enumerates it
  today (`meshstudio`'s kit and `export` command); `brepio` and `imageio` gain the same accessor when one of their own
  consumers enumerates, not before (`G8`).
- **Boundary**: the table IS the **read/write contract** - every value in it can be read and written; for an extension
  outside it `load()` returns `Unsupported` instead of passing through assimp's forty-odd formats (`.3ds`/`.x`/`.x3d`
  are therefore no longer supported by default).
- **Price**: `G9` - adding a format edits the table and recompiles (one line); in return, reading, writing and the
  chooser have exactly one answer.

### 2.2 Failure is a value

- **What**: `load`/`loadMerged` return `vn::io::Result<vn::sptr<T>>`; `exportAs` returns `IoError` (`Ok` means
  success).
- **Why**: `G4`, `G6` - one return value states both success and cause; `Vfs` and `ZipArchive` already use `Result`, so
  out-parameters and exceptions side by side would be two sets of rules.
- **Boundary and price**: `Result` carries the failure **classification** only, not assimp's or OCCT's error text; under
  value semantics `sptr` costs one more atomic count, which is negligible against parsing (`G10`).

### 2.3 State belongs to the instance

- **What**: `Options` are given at construction and read-only afterwards; the cache belongs to the loader, and
  `clearCache()` releases it explicitly
  (`../decisions/ADR-2026-10-22-cache-unbounded-explicit-release.md`).
- **Why**: `G4` - a shared mutable singleton turns "whose options are in effect" into an implicit convention; both
  consumers have already switched to local instances.
- **Boundary**: `defaultInstance()` is not kept; the cache's lack of thread safety is stated on the class (`N1`)
  instead of being papered over with `mutable` + `const`.

### 2.4 One writer, three targets, two shapes

- **What**: each format has exactly one formatting implementation; `exportAs(path)`, `exportAs(stream)` and
  `createSource()` all build on it, with one set for `Mesh` and one for `Model`; a non-streaming format (`.gltf` needs
  its `<file>.data` buffer companion, `.3mf` needs a path) is rejected by `streamable == false`.
- **Why**: `G1`, `G5` - today the assimp path and the native STL/OBJ path do **not promise the same output**; once
  gathered, "one content, three targets" becomes testable.
- **Flattening belongs to the writer, not to us**: registering the `stl`/`ply` exporters forces
  `aiProcess_PreTransformVertices` (it copies the scene first and then processes it), while OBJ accumulates the node
  matrices itself and writes the vertices through them; we only build an honest aiScene (nodes carry local transforms).
  Neither merging into a single mesh nor boolean union is part of the contract - STL/PLY already write several meshes
  into one file.
- **`createSource()` is a framework capability, not a convenience overload**: `DataSource` is iobase's in-package
  writing channel, so in-package writing touches no temporary file and does not force the caller to route around one
  (`G7`). `G8`'s consumer answer is known to be "none", yet it stays - the consumer IS this capability.

### 2.5 brepio mirrors meshio, with an optional backend

- **What**: `BrepLoader` / `BrepExporter` have the same shape as meshio (`G6`): one entry each for a path, a stream and
  a data source; neither takes options.
- **Why**: `G8` - the placeholder `Options`, `OptionsHash`, the abstract exporter base class and `canExport` have no
  consumer; there is one kind of shape, and "can it be exported" is simply `isValid()`.
- **Optional backend**: `find_package(OpenCASCADE QUIET)`; when found it is linked PRIVATE and `VN_BREPIO_HAS_OCCT` is
  defined, when not found only the contract remains: `supportedExtensions()` is empty, `load` / `exportAs` answer
  `Unsupported`, and so does the source's `error()` - **no exceptions**, since that would add a third failure channel to
  reading and writing. No FetchContent (`G10`: hundreds of MB, builds measured in tens of minutes, and only brep needs
  it).

### 2.6 `BrepShape` holds the shape it loaded

- **What**: `setShape(std::shared_ptr<const TopoDS_Shape>)` takes ownership, and `shape()` returns a borrowed view
  (`G10`).
- **Why**: with today's `setShape(TopoDS_Shape*)` nobody is responsible for releasing it, so it dangles or leaks as soon
  as the loader returns.
- **Boundary**: geometry only forward-declares `TopoDS_Shape`, it includes no OCCT header and links nothing;
  `make_shared` happens on the brepio side, and the deleter is type-erased with the `shared_ptr`, so destruction on the
  geometry side is safe.

### 2.7 A B-rep read reports its parse and translation and observes the range's stop

- **What**: `BrepLoader::load(path, ProgressRange = {})` and `load(istream&, BrepFormat, ProgressRange = {})` take
  the same move-only `ProgressRange` as `MeshLoader`. The loader opens its own `ProgressScope` from it; the parse owns
  a stated share (`kParseShare`, 0.15) that a STEP file fills by the bytes OCCT's scanner pulls through the stream.
  `CountingStreamBuf` is installed for every STEP parse (known or unknown byte length): it refills a 64 KiB get area
  from the inner stream, checks the range's cancellation on every refill (at most every 64 KiB of input consumed),
  ends the stream at the next refill when cancelled, and reports each refilled block into the parse stage when the
  length is known (when unknown, the share reports as one step when the parse returns). An IGES parse reports its
  share as one step when the file read returns, and the translation (`TransferRoots`) reports OCCT's own position
  through an adapter over `Message_ProgressIndicator` that answers OCCT's `UserBreak()` from the range's
  cancellation. A BREP read has no translation phase: `BRepTools::Read` receives the adapter's own range and reports
  its read through it. An assembly read reserves a conversion share (`kAssemblyConversionShare`, 0.10) after the
  reader: STEP/IGES use parse 0.15, transfer 0.75 and conversion 0.10; BREP uses shape read 0.90 and conversion 0.10.
  The XCAF product graph is first walked into shared part references and body shapes, then the XCAF document and its
  process lock are released before each body is indexed into a `brep::Body`/`Topology`. Body materialization runs on
  the process-wide thread pool for more than one body, writes deterministic per-body slots, reports one conversion
  step per completed body and drains every queued task on cancellation. Both STEP entries pass `stepReadParameters()`
  (`ReadTessellated = OnNoBRep`, UTF-8, no sub-shape names), which first runs `STEPControl_Controller::Init()` and
  `STEPCAFControl_Controller::Init()` once before `DESTEP_Parameters::InitFromStatic()`: the `Interface_Static` names
  the call reads belong to the controllers, and before one exists every lookup answers zero (`P8`); the XCAF reader
  disables the unused color/layer/props/metadata/GDT/material/view/SHUO/product-metadata passes because the source
  consumes only names, transforms and geometry. A stopped read answers `IoError::Cancelled`, produces no solid or
  assembly and caches nothing.
- **Why**: `G1`, `G6` - one progress vocabulary: the caller (BrepStudio's assembly read/convert path) carves the
  read band once and the loader decides how its work divides it, as `MeshLoader` reports its read and build shares.
  `G10` - the reader knows where it is (OCCT reports entity-level progress through its own scope, and a STEP parse
  pulls the document through the stream it is handed) while the caller states only how much of its scale the call
  owns; a parse that reported nothing until it returned left the bar indeterminate through the slowest half of the
  read. The cancellation boundary sits on the same stream wrapper (`G1`, `G5`): one object reports the scan and
  stops it, so progress and cancellation cannot drift apart.
- **Boundary and price**: the range is passed by value and consumed; an empty range is unobserved (detached scope).
  OCCT 8's `XSControl_Reader::ReadFile` / `ReadStream` take no progress range (only `TransferRoots` does), so a STEP
  parse is reported by the bytes its scanner pulls through `CountingStreamBuf` (installed unconditionally, known or
  unknown length) and cancelled by ending that stream at the next 64 KiB refill check
  (`../decisions/ADR-2026-12-27-step-parse-cancels-through-its-stream.md`); an IGES parse reports its share as one
  step when the file read returns, and a stop arriving inside it is answered after the read returns because OCCT 8's
  work library has no stream read there. The price (`G10`) is a truncated parse: OCCT may report a parse failure
  diagnostic through its default messenger before the loader maps the cancelled read to `Cancelled`, and the loader
  caches nothing; muting the process-wide messenger to hide that line would also hide real parse failures (`G11`).
  `BrepExporter` takes no progress parameter (neither does `MeshExporter`; the band closes after the write returns).
  `MeshStudio` is mesh-only and does not consume `brepio` (`ADR-2026-12-27-meshstudio-is-mesh-only.md`). XCAF document
  creation, transfer, label-graph extraction and close run under one process-local lock because `XCAFApp_Application`
  and `XCAFDoc_ShapeTool::AutoNaming()` are process-wide; body topology materialization runs after the lock is
  released because it only reads copied shape handles (`G10`, `G11`). Concurrent XCAF assembly reads/writes serialize
  at the document boundary.

### 2.8 Comparison with VMR

| VMR | This design |
|---|---|
| four entries `load`/`loadMerged`; `format` is a writer-name string | the entries stay; the format becomes an enum (`G4`: the name says what comes back) |
| cache grouped by `Options` + a `Default()` singleton | deleted: options and cache both belong to the instance (`G4`, `G11`) |
| `IsSupportedFormat`, the abstract `BrepExporter`, `canExport`, the placeholder `Options` | deleted (`G8`); format questions all go to `formatFromPath()` |
| `createSource(mesh \| model)` | kept (a framework capability, `G7`) |

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Format vocabulary and capability table | enum + three free functions + `supportedExtensions()` | in place |
| F2 | `MeshLoader` | path/stream → `Model` or a merged `Mesh`, cached by content | in place |
| F3 | `MeshExporter` | `Mesh`/`Model` → path / stream / data source; flat formats flattened by the writer | in place |
| F4 | `BrepLoader` / `BrepExporter` | STEP / IGES / BREP, path and stream, progress and stop | in place (OCCT optional) |
| F5 | `BrepShape` ownership | a `shared_ptr` takes over the OCC shape | in place |
| F6 | File chooser interface | `supportedExtensions()` is the only filter source | already used by `brepstudio` (B-rep formats); MeshStudio is mesh-only |

### 3.1.1 F1 Format vocabulary and capability table

- **Behaviour**: the `MeshFormat` / `BrepFormat` enums + `formatFromPath()` / `formatName()` / `formatInfo()` +
  meshio's `allFormats()` + `supportedExtensions()`; the table answers `extension` / `has_encoding` / `streamable`.
- **Constraints/requirements/acceptance**: `C1`, `R1`, `R3`, `T1`, `T2`.
- **Caveats**: `N1`; `Gltf`/`ThreeMf` need a second file or a path ⇒ `streamable == false`; only `Stl`/`Ply`/`Fbx`
  honour `Options::encoding`.

### 3.1.2 F2 `MeshLoader`

- **Behaviour**: `load()` keeps the structure (node tree / several meshes / materials), `loadMerged()` flattens it into
  one `IndexedTriangleMesh`; one entry for a path and one for a stream; `clearCache()`. A default material the importer
  invents because the file names none (assimp's `AI_DEFAULT_MATERIAL_NAME` for STL, and PLY's unnamed material with all
  three colours white, Gouraud shading and two-sided state) is **not reported to the caller**: the entry stays "no
  material", the same as the file (once a white specular folds into metallic 1, a model renders black in a scene
  without an environment map, see `graphics-material.md` 3.6).
- **Scale**: neither post-processing set **welds vertices** (`aiProcess_JoinIdenticalVertices` is not in the list and
  there is no switch for it). A CAD-exported part carries its own vertices per face (per-face colour + per-face normal),
  coincident corners are never equal, and welding cannot merge them - so all it would cost is "one hash entry per
  corner", and a triangle soup (STL, 3 corners per triangle) is exactly where it is most expensive: a 1.8 GB / 37.7M
  triangle part was measured being OOM-killed with welding on and read in 12.5 GiB without it. The price is that such a
  document carries one copy of duplicated vertices too many; the way it is read does not change.
- **Values the file states are not rewritten**: `aiProcess_FixInfacingNormals` is likewise not in the list - it
  heuristically decides a mesh faces inward and flips its normals, which replaces the file's fact with a guess; if the
  file says inward, inward is what is handed back, and a consumer that needs otherwise detects it itself. Each
  post-processing set does only two things: fill in missing channels (`Triangulate`, `GenNormals`) and drop values
  provably not geometry (`FindInvalidData`); the excluded passes stay in the code as a comment at the end of the list.
- **Constraints/requirements/acceptance**: `C2`, `C3`, `R2`, `R4`, `T3`, `T4`. **Caveats**: `N2`, `N3`, `N4`, `N6`.

### 3.1.3 F3 `MeshExporter`

- **Behaviour**: six entries: `exportAs(mesh|model, format, path|stream)` and `createSource(mesh|model, format)`.
  Names travel as UTF-8 `vn::String` bytes into assimp's fixed 1024-byte `aiString`, where they are truncated only on a
  UTF-8 code-point boundary so JSON/XML outputs stay valid UTF-8. Non-binary glTF appends `.data` to the main file's
  full name (e.g. `model.gltf` -> `model.gltf.data`) for its buffer companion and rewrites that buffer's
  `buffers[].uri` to the companion's basename as a percent-encoded relative URI, so the pair is unmistakable, spaces
  and non-ASCII names stay valid UTF-8/URI text and it is not a standalone `.bin` artifact; the loader decodes
  `%XX` when resolving a sibling file. GLB packs JSON and buffer into one file.
- **Constraints/requirements/acceptance**: `C4`, `C5`, `R1`, `R2`, `T1`, `T5`, `T7`.
- **Caveats**: a source in an assimp format puts the whole file in memory on the first pull (`size()` is known); only
  native STL/OBJ is record by record.

### 3.1.4 F4 `BrepLoader` / `BrepExporter`

- **Behaviour**: `load(path, portion)`, `load(stream, format, portion)`, `exportAs(shape, format, path | stream)`,
  `createSource(shape, format)`; the read entries take a `vn::progress::ProgressRange` (2.7). The additive assembly
  entries `BrepLoader::loadAssembly()` and `BrepExporter::exportAssembly()` read/write the immutable `brep::Assembly`
  product-structure graph (XCAF STEP; 2.11 in `brep-source.md`); `exportAssembly` accepts STEP only and keeps the
  single-shape writer unchanged.
- **Constraints/requirements/acceptance**: `C6`, `R2`, `R4`, `R5`, `T6`, `T12`, `T13`, `T14`.
- **Caveats**: the format of a stream is mandatory - OCCT's reader picks by format and does not sniff the content the
  way assimp does. The path entry hands the OCCT readers the path's UTF-8 bytes (`OSD_OpenStream` decodes a `const
  char*` path as UTF-8 on Windows, as `MeshLoader` already does for Assimp), never the ANSI `path::string()` (`P6`).
  The progress split, the STEP parse stream cancellation and the IGES parse residual are `N7`; a break leaves no
  shape to use (`P7`).

### 3.1.5 F5 `BrepShape` ownership

- **Behaviour**: `setShape(std::shared_ptr<const TopoDS_Shape>)` takes over, `shape()` borrows, `isValid()` = non-null.
- **Constraints/acceptance**: no OCCT header and no link on the geometry side; `T8`.

### 3.1.6 F6 File chooser interface

- **Behaviour**: `supportedExtensions()` is generated from the table (lowercase, with the leading dot);
  **constraints/acceptance**: `C1`, `T1`.

## 4. Public Interface

The format vocabulary (both modules use the same names and shapes; `BrepFormat` has no capability table, all three of
its formats are single-file):

```cpp
// vn::meshio
enum class MeshFormat : std::uint8_t { Unknown = 0, Stl, Obj, Ply, Gltf, Glb, Fbx, Collada, ThreeMf };
struct MeshFormatInfo { const char* extension; bool has_encoding; bool streamable; };  // Unknown → all empty
const char*           formatName(MeshFormat) noexcept;                                 // "stl"
MeshFormat            formatFromPath(const std::filesystem::path&) noexcept;           // unknown → Unknown
const MeshFormatInfo& formatInfo(MeshFormat) noexcept;
std::span<const MeshFormat> allFormats() noexcept;                                     // the table's order; Unknown is not a member

// vn::brepio - same names and shapes; no capability table (all three are single-file)
enum class BrepFormat : std::uint8_t { Unknown = 0, Step, Iges, Brep };
const char* formatName(BrepFormat) noexcept;                                           // "step"
BrepFormat  formatFromPath(const std::filesystem::path&) noexcept;
```

### 4.1 `vn::meshio` - `MeshLoader` / `MeshExporter`

| Interface | Contract | Notes |
|---|---|---|
| `static supportedExtensions()` | generated from the table, lowercase with dots | the file chooser's only filter source (`C1`) |
| `Options{ scale_mode, auto_scale_output_unit, custom_scale_factor }` | given at construction, `options()` read-only | two policies = two loaders |
| `Result<sptr<Model>> load(path)` / `load(istream&, MeshFormat hint = Unknown)` | keeps the node tree/meshes/materials | a path and a byte stream hit the same cache (`C3`) |
| `Result<sptr<Mesh>> loadMerged(same)` | flattened into one `IndexedTriangleMesh` | the only entry that carries `PreTransformVertices` (`N6`) |
| `void clearCache()` | releases the geometry in the cache | explicit release, no cap |
| `Options{ scale_factor, encoding }` | given at construction, `options()` read-only | `encoding` only affects formats with `has_encoding` |
| `IoError exportAs(mesh\|model, MeshFormat, path)` | writes the file and creates parent directories; the writer flattens flat formats | a `Model`'s companion parts (OBJ's `.mtl`, glTF's `<file>.data` buffer) go to the same directory |
| `IoError exportAs(mesh\|model, MeshFormat, ostream&)` | one self-contained content into one stream | `streamable == false` ⇒ `Unsupported` (`C4`); losing only a companion part is dropped and stated |
| `shared_ptr<DataSource> createSource(mesh\|model, MeshFormat)` | the lazy version of `exportAs(stream)`: produced on the first pull, replayed by `rewind()` | a framework capability: in-package writing touches no temporary file (`G7`) |

### 4.2 `vn::brepio` - `BrepLoader` / `BrepExporter`

| Interface | Contract | Notes |
|---|---|---|
| `static supportedExtensions()` | `.stp` `.step` `.igs` `.iges` `.brep` | the same shape as meshio (`G6`) |
| `Result<sptr<BrepShape>> BrepLoader::load(path, ProgressRange portion = {})` | picks the reader by extension | content-fingerprint cache, `clearCache()`; reports parse + translation progress and observes the range's cancellation (2.7) |
| `Result<...> BrepLoader::load(istream&, BrepFormat, ProgressRange portion = {})` | the stream's format is **mandatory** | OCCT does not sniff; drains with cancellation (64 KiB chunks), then the same progress split |
| `IoError BrepExporter::exportAs(shape, BrepFormat, path \| ostream&)` | both targets are one implementation | no options |
| `Result<sptr<const brep::Assembly>> BrepLoader::loadAssembly(path \| istream&, ...)` | XCAF product-structure read; STEP preserves shared definitions/occurrences/transforms, IGES/BREP synthesize one part | additive; `brep-source.md` 2.7 |
| `IoError BrepExporter::exportAssembly(Assembly, BrepFormat, path \| ostream&)` | validates the source snapshot and writes its reachable shared definition/occurrence graph as STEP product structure; only STEP supports product-structure writing | additive; stable ids/display state not written (`brep-source.md` 2.11) |
| `shared_ptr<DataSource> BrepExporter::createSource(shape, BrepFormat)` | the same lazy contract as meshio; without the backend `error()` is `Unsupported` | a framework capability (`G7`) |

### 4.3 `vn::models::BrepShape` (ownership only changes)

| Interface | Contract |
|---|---|
| `const TopoDS_Shape* shape() const` | borrowed; null when unset |
| `void setShape(std::shared_ptr<const TopoDS_Shape>)` | takes ownership (replacing today's raw pointer) |
| `bool isValid() const` | `shape() != nullptr` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- `C1` The enum and the table are the only format vocabulary: `allFormats()`, `supportedExtensions()`, `formatFromPath()`
  and both ends of reading and writing take it from there, and no second copy is hand-written - a caller that offers
  formats iterates `allFormats()` instead of ranging the enum.
- `C2` The cache key is the file's content fingerprint; options belong to the instance, so the key carries none.
- `C3` A stream entry first lands the stream as one run of bytes and then parses it, hitting the same cache entry as the
  path entry.
- `C4` A format with `streamable == false` returns `IoError::Unsupported` for the stream / source targets; it does not
  start producing and fail later.
- `C5` Writing a `Model` to a path may write companion files; `stream` / `source` hold one self-contained content only:
  a format that must have a second file (`.gltf`, `.3mf`) returns `Unsupported`, while one that loses only a companion
  part (OBJ's `.mtl`) drops it and states so.
- `C6` Without OCCT, `supportedExtensions()` is empty and `load` / `exportAs` / the source's `error()` all answer
  `Unsupported`; `formatFromPath` answers as usual (a format is a format, a capability is a capability). The empty
  answer must be a **failure value**, never `Ok` + a null pointer.

### 5.2 Requirements

- `R1` Every enum value can be written and read back (round-trip cases, `T1`); a `streamable` value must also let
  `createSource()` produce the same content (`T5`).
- `R2` A public header uses base-module types only (iobase / geometry / runtime / crypto); no third-party library leaks
  out.
- `R3` Reading, writing and the chooser give one consistent answer for the same format (`T1` pins both sides).
- `R4` A failure must be classified: `NotFound` / `InvalidData` / `Unsupported` / `IoFailure`, never just an empty
  answer.
- `R5` A B-rep read reports progress and observes cancellation through the `ProgressRange` it is handed: a STEP parse
  reports the bytes OCCT's scanner pulls through the stream (when the length is known) and ends that stream at the next
  chunk check, a BREP read reports OCCT's own read progress, and the OCCT translation reports continuously and stops
  through its break check; an IGES parse reports as one step when it returns, a stop arriving inside it is answered
  when it returns, and a stopped read answers `Cancelled`, produces no solid and caches nothing.

### 5.3 Invariants

- `N1` A loader's cache is not thread-safe; one loader instance is used from one thread at a time (the class comment
  carries the `@warning`).
- `N2` The path entry reads the file twice: once for the fingerprint, once for the parse. That is the price of "never
  return stale geometry".
- `N3` `ScaleMode::Auto` judges mm/m by default from a 10-source-unit AABB diagonal and then converts to
  `auto_scale_output_unit`.
- `N4` A stream entry has no real file name: OBJ's `mtllib` is not resolved (use the path entry when a companion file is
  needed).
- `N5` `Result`'s `*` / `->` are undefined behaviour on failure; test `ok()` first.
- `N6` `aiProcess_PreTransformVertices` appears only in `loadMerged()`'s post-processing; `load()` with it would destroy
  the node tree.
- `N7` `XSControl_Reader::ReadFile` / `ReadStream` take no progress range: a STEP parse is reported by the bytes the
  scanner pulls through the stream it is handed (`CountingStreamBuf`, installed for both known and unknown lengths,
  refilling a 64 KiB get area) and cancelled by ending that stream at the next refill check; OCCT's translation and
  `BRepTools::Read` report through `Message_ProgressIndicator`. IGES has no stream read in OCCT 8's work library, so
  its parse reports the share as one step when the read returns and a stop arriving inside it is answered after it
  returns. The parse share `kParseShare` (0.15) and assembly conversion share `kAssemblyConversionShare` (0.10) are
  stated split estimates; conversion reports per body and checks cancellation only between bodies, so one very large
  body's topology build is not interruptible inside `makeBody()`. OCCT logs a parse failure diagnostic for the
  truncated STEP stream before the loader answers `Cancelled`.

## 6. Caveats and Traps

| # | How it fails | How to detect it | How to prevent it |
|---|---|---|---|
| P1 | adding `PreTransformVertices` to `load()`: the node graph is deleted and transforms are baked into vertices | `ModelLoadTest`'s "the transform stays on the node" | `N6`; keep the two post-processing lists separate |
| P2 | dereferencing an empty `Result` (`m->name()`) | `N5`; `[[nodiscard]]` warns about the missed check | `if (!r)` before `r.value()` |
| P3 | assuming `createSource(mesh, Gltf)` writes record by record, when in fact the first pull holds the whole file in memory | `T5` pins only STL's exact length and record-by-record behaviour | state it per format in the `createSource()` comment |
| P4 | adding a singleton back to save one local object | review rejects it on `G4` | 2.3 is a design decision |
| P5 | flattening once yourself and then handing a transformed scene to assimp ⇒ STL/PLY are transformed twice | export a model with a translation and read it back: the bounding box is offset by double | the scene stores local transforms only, and flattening is done by the writer alone (`stl`/`ply` already force it) |
| P6 | handing an OCCT reader `path.string()` (the ANSI code page) instead of UTF-8 bytes: on Windows the reader decodes `const char*` as UTF-8, so a path outside the ANSI code page cannot be opened and the load fails `InvalidData` in milliseconds | `BrepIoTest.ReadsAndWritesANonAsciiPath`; a model with a Chinese name fails like a missing file | spell the path with `u8string()` (`readerPath()`), the same way `MeshLoader` hands Assimp `u8string()` |
| P7 | using the shape a cancelled OCCT transfer produced (or caching it): `UserBreak` makes `TransferRoots` return early and `OneShape()` is null or partial | `BrepIoTest.CancellingInsideTheOcctTranslationAnswersCancelledAndCachesNothing`; the load answers `Cancelled` and the file reads whole afterwards | check `stage.isCancelled()` after `TransferRoots` and before `wrap()` / the cache, and return `Cancelled` |
| P8 | reading `DESTEP_Parameters::InitFromStatic()` before any OCCT STEP controller exists: every `Interface_Static` lookup answers zero (precision, product and shape modes), the transfer yields an empty compound and a process' first STEP read answers `InvalidData` while a retry in the same process succeeds | `brepstudio_cli_convert` (the fresh CLI process reads before anything writes); `brepstudio-cli convert <file.step> <out>` in a new process answers `could not read the B-rep file (InvalidData)` | `stepReadParameters()` runs `STEPControl_Controller::Init()` and `STEPCAFControl_Controller::Init()` once before `InitFromStatic()` (2.7) |

## 7. Rejected Options

| # | Option | Reason | ADR |
|---|---|---|---|
| D1 | keeping two format vocabularies (read by extension, write by writer name) | `G1`: two names for one format inevitably drift | - |
| D2 | keeping the `IoError*` out-parameter on `load` | `G4`: success and result split across two parameters | - |
| D3 | keeping the abstract `BrepExporter` base class | `G8`: its only implementer is a test double | - |
| D4 | keeping the four public source classes | `G1`/`G8`: four classes express one `createSource()` | - |
| D5 | merging robotics' STL source into meshio | `G10`: it would make robotics carry assimp for one STL writer | - |
| D6 | turning off stream / source for `Model` (path only) | `G4`: a model that fits one file should not be forced to hit the disk first; the price is one flatten | - |
| D7 | type-erasing `BrepShape` with `shared_ptr<const void>` | `G4`: every access needs a `static_cast`, leaving type safety to a convention | - |
| D8 | keeping the assimp registry as the read contract | `G1`: a read table and a write table, back to item 1 of 1.1 | - |
| D9 | a cross-module format-reader registry (`registerLoader()` + plugins) | no consumer (`G8`); it brings back a global mutable registry whose registration order and lifetime nobody owns (`G11`); the modules' options and returned shapes already differ (`Model` / `Mesh` / `BrepShape` / `PointCloud` / `Image`), so a unified entry could only degrade into `any` and push the type decision onto every caller (`G4`, `G7`). When "just read some file" is really wanted, the answer is a **static dispatch table** at the caller's layer (one function that explicitly lists "extension → concrete loader" plus a priority), not a registry. | - |
| D10 | a plugin format registry inside `meshio` (`registerMeshFormat()` + a `MeshFormat` value type) | the built-in format library would own process-wide plugin state (`G11`), force every format through `vn::models::Model`, and restate the document type's open/save facts (`G1`); the document model's format registry is the one home (`appfw-document-model.md` 2.12) | `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md` |
| D11 | Leaving the STEP parse uncancellable until `ReadStream` returns | A stop during a large parse answers only after the whole scan and cannot bound a shutdown drain (`G3`, `G4`, `G10`); the range's contract would promise cancellation the parse does not observe (`G4`) | `../decisions/ADR-2026-12-27-step-parse-cancels-through-its-stream.md` |
| D12 | Abandoning a parse worker/process or muting OCCT's default messenger to hide the truncated-stream diagnostic | A live OCCT stack cannot be killed or abandoned safely (`G10`, `G11`); process isolation moves the job into a second protocol (`G7`); global muting hides real parse failures (`G1`, `G4`, `G11`) | `../decisions/ADR-2026-12-27-step-parse-cancels-through-its-stream.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
|---|---|---|
| T1 | value by value: every enum value can be `exportAs(path)`-ed and read back with `loadMerged`; `supportedExtensions()` equals the table item by item | `MeshIoTest.FormatVocabularyIsTheReadContract`, `TheExtensionTableNamesWhatTheLoaderActuallyReads` |
| T2 | extension and enum give one answer: `formatFromPath("a.DAE") == Collada`, `exportAs(..., Collada, "a.dae")` succeeds | `MeshIoTest.DaeAndColladaAreOneFormat` |
| T3 | failure classification: a missing file is `NotFound`, bad bytes are `InvalidData`, an extension outside the table is `Unsupported` | `MeshIoTest.LoadSaysWhyItFailed` |
| T4 | cache: two loads of the same bytes hit the same object; the object is rebuilt after `clearCache()` | `MeshIoTest.LoadCachesSameFile` |
| T5 | source: for every `streamable` format, `createSource()` matches `exportAs(stream)` byte for byte | `MeshSourceTest.MatchesTheStreamEntry` |
| T6 | brepio: without OCCT `load` returns `Unsupported`; `formatFromPath` / `supportedExtensions` are correct | `BrepIoTest.LoadRefusesWithAValueNotAnException` |
| T7 | `Model` → STL: a node with translation/scaling is exported and read back, and the bounding box equals the world-space result (the transform is applied exactly once), with materials and hierarchy dropped | `MeshIoTest.ModelToStlAppliesTransformsOnce` |
| T8 | `BrepShape` with no shape set has `isValid()` false; `setShape({})` clears it | `BrepIoTest.AnEmptyShapeIsNotValid` |
| T9 | OCCT round trip: box → STEP / IGES / BREP → read back `isValid`; a stream entry of the same bytes hits the same cache | `BrepIoTest.ExportsABoxAndReadsItBack` |
| T10 | the list IS the table: no `Unknown`, no duplicate, one entry per extension, and each row's own extension leads back to it (`C1`) | `MeshIoTest.TheFormatListIsTheTable` |
| T11 | a non-ASCII directory and file name round-trip through STEP / IGES / BREP, the same as an ASCII path | `BrepIoTest.ReadsAndWritesANonAsciiPath` |
| T12 | a STEP read reports monotonic progress between the endpoints and reaches 1.0 on both the path and the stream entry | `BrepIoTest.ReadingAStepFileReportsProgressBetweenTheEndpoints`, `BrepIoTest.ReadingAStepStreamReportsProgressBetweenTheEndpoints` |
| T13 | a stop requested before the read, inside the STEP parse or inside the OCCT translation answers `Cancelled`, returns no solid and caches nothing | `BrepIoTest.CancellingBeforeTheReadAnswersCancelled`, `BrepIoTest.CancellingInsideTheStepParseStopsTheScanBeforeTheParseShareEnds` (both `load()` and `loadAssembly()`), `BrepIoTest.CancellingInsideTheOcctTranslationAnswersCancelledAndCachesNothing` |
| T14 | a STEP parse reports positions inside its 0.15 share before it ends (bytes pulled through the stream) on both the path and the stream entry; a BREP read reports OCCT's own interior progress | `BrepIoTest.ReadingALargeStepFileReportsProgressInsideTheParse`, `BrepIoTest.ReadingALargeStepStreamReportsProgressInsideTheParse`, `BrepIoTest.ReadingABrepFileReportsProgressThroughItsReader` |
| T15 | an assembly read reports progress inside its 0.10 conversion band before 1.0, and a stop requested in that band answers `Cancelled` without caching the refused snapshot | `BrepIoTest.AssemblyReadReportsProgressInItsConversionBand`, `BrepIoTest.CancellingInsideTheAssemblyConversionAnswersCancelledAndCachesNothing`, `BrepIoTest.BrepAssemblyReportsConversionProgressAndCancelsAndCachesNothing` |
| T16 | non-binary glTF writes its buffer as the main file's full name plus `.data`, rewrites only `buffers[].uri` as a percent-encoded relative URI (leaving a node named like the old `.bin` alone), and reloads through that URI including a space and non-ASCII path | `MeshIoTest.GltfWritesItsBufferAsAGltfDataCompanion`, `MeshIoTest.GltfCompanionRewriteLeavesMatchingNodeNamesAlone` |
| T17 | long UTF-8 mesh/node names are truncated on a code-point boundary into assimp's `aiString`, keeping the glTF JSON valid UTF-8 and reloadable | `MeshIoTest.LongUtf8NamesAreTruncatedOnCodePointBoundaries` |

## 9. Status and Evolution

### 9.1 Current state

The public face is implemented as described here: meshio is complete (the format table, `Result`/`IoError`, six export
entries, `createSource()`), and brepio's API and failure semantics are in place; OCCT reading and writing is still the
gap.

### 9.2 Known gaps

- OCCT is only connected when the configuration finds it: `find_package(OpenCASCADE CONFIG QUIET)` is not forced, and a
  build that does not find it has an empty extension list and answers reading and writing with `Unsupported` (`C6`).
- `.3ds` / `.x` / `.x3d` are outside the table; add one enum value and one table entry when needed.
- PLY has no native record-by-record writing; `createSource()` holds an assimp format's whole content in memory.
- robotics/io's `StlMeshSource` and meshio's STL writer are a deliberate duplication (`D5`).

### 9.3 Compatibility / migration

The public face is a breaking change: `format` became an enum, the read entries return `Result`, the write entries
return `IoError`, and `defaultInstance()` / `isSupportedFormat()` plus the four source classes are gone. Every call site
inside the repository (`brepstudio`, `meshstudio`, `urdf2vine`, both test suites) has migrated; a caller outside the
repository follows §4 for the new signatures.

## 10. References

- VMR reference implementation: `VMeshLoader.h`, `VMeshExporter.h`, `VBrepLoader.h`, `VBrepExporter.h` under
  `D:\PROJS\VMR\src\scene_core\include\vmr\io`.
- Current implementation: `src/loaders/meshio`, `src/loaders/brepio`; vocabulary sources:
  `src/base/iobase/sdk/vine/io/IoError.hpp` (`Result` / `IoError`) and `src/base/iobase/sdk/vine/io/Stream.hpp`
  (`DataSource`).
- Decisions and notes: `../decisions/ADR-2026-10-22-cache-unbounded-explicit-release.md`, `../memory/loaders.md`.
