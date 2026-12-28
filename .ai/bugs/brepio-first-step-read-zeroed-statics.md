# brepio: the first STEP read in a process used zeroed OCCT static parameters and answered InvalidData

- **Status**: Fixed (2026-12-28); `brepstudio_cli_convert` (a fresh CLI process reading a STEP fixture as its first
  read) covers the cold-start path.
- **Found**: 2026-12-28, reported from BrepStudio: the first open of a STEP file after launch showed `文档无法打开`
  and opening the same file a second time worked.
- **Module**: `src/loaders/brepio`
- **Files**: `src/ReadSupport.cpp` (`stepReadParameters`), `src/ReadSupport.hpp`, `src/XcafAssemblyReader.cpp`
  (`readStepAssembly` calls the helper before constructing its reader)

## Symptom and impact

In a freshly started BrepStudio process the first `open_document` of any STEP file failed: the log showed
`brepstudio: could not read the B-rep file (InvalidData)` and the command answered the `文档无法打开` message, while
the next attempt on the same file opened. Every run of `brepstudio-cli convert <in.step> <out>` failed the same way
(`could not read the B-rep file (InvalidData)`, exit 1) because each run is a fresh process; a 11 KB `pad.stp` and the
reported `R:/models/models/ZNH02-020-C.step` both failed.

## Root cause

`stepReadParameters()` called `DESTEP_Parameters::InitFromStatic()` before anything in the process had constructed a
STEP reader or writer. `InitFromStatic()` reads `Interface_Static` entries that OCCT registers only once a STEP
controller exists: `Interface_Static::Standards()` (run by the `XSControl_Controller` constructor) registers the
`XSTEP` names such as `read.precision.val`, the `STEPControl_Controller` constructor registers the `step` family,
and `STEPCAFControl_Controller::Init()` registers the `stepcaf` family. `Interface_Static::IVal` / `RVal` answer 0
for an unknown name, so the parameters carried zeros (precision, shape-representation, product and assembly modes,
...); the XCAF transfer then produced an empty compound, `partForLabel` found no body shapes and
`BrepLoader::loadAssembly` answered `InvalidData`. A retry in the same process succeeded because the failed attempt
had already constructed a `STEPCAFControl_Reader`, which initialized the controllers.

The regression came in `017bb7132 perf(brep,brepio): streamline and parallelize B-rep reading`, which lifted
`stepReadParameters()` above the reader construction (the earlier code built `STEPCAFControl_Reader` first and read
its parameters afterwards). The existing round-trip tests did not see it because they write a STEP file with
`STEPCAFControl_Writer` before reading it, which initializes the same statics.

## Fix

`stepReadParameters()` now runs `STEPControl_Controller::Init()` and `STEPCAFControl_Controller::Init()` once via a
`std::call_once` helper (`ensureStepControllersInitialized`) before `DESTEP_Parameters::InitFromStatic()`. The helper
owns the initialization rule, so no caller has to construct a reader first; the header states the guarantee and the
reason.

## Verification

- Before the fix: `brepstudio-cli convert R:/models/models/pad.stp <out>.obj` (fresh process) exited 1 with
  `could not read the B-rep file (InvalidData)`; the same for `ZNH02-020-C.step`, and the BrepStudio log recorded
  `brepstudio: could not read the B-rep file (InvalidData)` for the failed first open before the successful retry.
- After the fix, each in a fresh process: `brepstudio-cli convert` on `pad.stp` and `ZNH02-020-C.step` exits 0 and
  writes the OBJ output (4 KB and 4.1 MB).
- `ctest -R brepstudio_cli_convert` passes: the script drives a fresh `brepstudio-cli convert` on a STEP fixture as
  the CLI's first read.
- `test_brepio` and `test_brepstudio` pass.

## Design constraints

**G1** (one owner for the rule: the helper that reads the statics also ensures they are registered), **G4** (the
helper's contract states the guarantee; no hidden "a reader must exist first" precondition) and **G11** (OCCT's
silent zero answer hid the failure; through this helper that state can no longer be reached).
