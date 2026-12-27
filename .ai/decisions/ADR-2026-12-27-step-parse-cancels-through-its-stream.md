# ADR-2026-12-27: STEP parse cancels through its stream

- Status: accepted
- Date: 2026-12-27
- Related: `../design/meshio-brepio-design.md` 2.7 / 3.1.4 / 5.2 / 5.3 / 6, `../memory/loaders.md`, `src/loaders/brepio/src/BrepLoader.cpp`, `src/loaders/brepio/sdk/vine/brepio/BrepLoader.hpp`

## Background

`BrepLoader` already reports STEP parse progress through `CountingStreamBuf`: it wraps the stream buffer OCCT's
scanner pulls, counts the bytes and feeds the parse stage. The wrapper did not check `ProgressScope::isCancelled()`,
so a stop requested during the parse was observed only after `XSControl_Reader::ReadStream()` returned. On a large
STEP file (tens of MB) Ctrl+C left the scanner consuming the rest of the file before the loader could answer
`Cancelled`; during application shutdown the drain bound could expire while that parse was still reading. Cancellation
was a promise made after the call instead of a boundary the parse observes while it runs.

OCCT 8's `XSControl_Reader::ReadFile` / `ReadStream` take no `ProgressRange` and never poll `UserBreak()` during the
parse; only `TransferRoots` and `BRepTools::Read` consult a `Message_ProgressIndicator`. The stream handed to the
reader is therefore the only hook the parse exposes while it runs.

## Options

| Option | Benefit | Cost / why it lost |
|---|---|---|
| A Wrap every STEP parse stream in `CountingStreamBuf`; check the range's cancellation in its reads (at most 64 KiB between checks) and end the stream on cancel; report parsed bytes into the parse stage when the length is known | Stops scanning at the next read/chunk; reuses the progress wrapper and the existing `ProgressScope` cancellation vocabulary (`G1`, `G6`); one cancellation boundary for `load()` / `loadAssembly()` and path/stream entries (`G4`, `G5`); cancelled read returns `Cancelled` and caches nothing (`G3`, `G11`); cost is bounded to 64 KiB of extra input (`G10`) | Truncating the stream makes OCCT report a parse failure diagnostic through its default messenger before the loader maps the cancelled read to `Cancelled`; the parser may build a partial in-memory shape before the loader discards it (§ Consequences) |
| B Leave the parse uncancellable and observe cancellation when `ReadStream` returns | No stream wrapper change; parse still reports progress through the same wrapper | The range's contract says a stop is observed, but the parse answers only after the whole scan (`G3`, `G4`); a stop during a large parse waits for seconds or minutes and cannot bound a shutdown drain (`G10`); a stuck cancellation is hard to diagnose (`G11`) |
| C Run the parse on a disposable worker/process and abandon it on cancel | The caller returns immediately | A C++ thread cannot be killed safely while it owns OCCT objects; process isolation adds IPC/serialization and a second parser process (`G7`); abandoning a live worker still races its stack and shared state (`G10`, `G11`) |
| D Globally redirect or mute OCCT's default messenger to suppress the truncated-stream diagnostic | No third-party diagnostic printed | Process-wide mutable state affects every OCCT user and cannot distinguish a cancelled stream from a real parse failure (`G1`, `G4`); hiding diagnostics that matter makes failures harder to locate (`G11`) |
| E Add a progress/cancellation hook to the STEP reader instead of the stream | Clean parser-level stop | OCCT 8 exposes no progress-aware `ReadStream`/parse API; patching or forking OCCT puts the change outside this module and adds a maintenance burden for one call site (`G5`, `G10`) |

## Decision

**Option A.**

- **Unconditional stream boundary.** `CountingStreamBuf` is installed for every STEP parse (`readStep()` and
  `readStepAssembly()`), whether the byte length is known or 0. It checks `ProgressScope::isCancelled()` in
  `underflow()`, `uflow()` and at most every `kStreamChunk` (64 KiB) inside `xsgetn()`, returning
  `traits_type::eof()` / fewer bytes once cancelled so OCCT's scanner stops consuming the document. When the byte
  length is known the pulled bytes advance the parse stage (`report_progress_` true); when it is unknown the wrapper
  still cancels, and the parse share reports as one step when the parse returns (`G1`, `G4`).
- **Outcome is classified once.** `parseAndTranslate()` / `parseAndTransferXcaf()` already check
  `scope.isCancelled()` after the parse and before the translation; a cancelled read answers `IoError::Cancelled`,
  produces no shape/assembly and caches nothing (`readThroughCache()` / `readAssemblyThroughCache()`). The original
  file is untouched (`G3`, `G4`, `G10`).
- **State the boundary once.** `BrepLoader.hpp` states the read-path contract; `meshio-brepio-design.md` 2.7 / `N7`
  and `.ai/memory/loaders.md` record the OCCT limitation and the accepted diagnostic. IGES keeps its stated
  limitation: OCCT 8's IGES work library has no stream read/progress hook, so its parse reports its share as one step
  when `ReadFile` returns and a stop arriving inside it lands after the read returns. BREP reads already stop through
  `BRepTools::Read`'s progress range.
- **Trade-off accepted.** `G10`: ending the stream makes OCCT see an I/O EOF and possibly print a truncated-stream
  parse diagnostic through its default messenger; the loader still maps the cancelled read to `Cancelled` and caches
  nothing. Option D is rejected because muting the process-wide messenger would hide real parse failures to hide one
  cancelled-parse line. The alternative (Option B) would keep a stop request waiting for the entire file scan, which
  is the failure this decision exists to remove.

## Consequences

- Good (`G3`, `G10`, `G11`): a stop during a STEP parse ends the scan at the next read (≤ 64 KiB of input between
  checks) instead of consuming the rest of the file; Ctrl+C and shutdown drains return `Cancelled` promptly and cache
  nothing.
- Good: one cancellation boundary covers `load()` and `loadAssembly()`, path and stream entries, and the wrapper is
  unconditionally installed so the contract has no unknown-length exception.
- Bad / cost (`G10`): a cancelled parse ends in a truncated stream, so OCCT can log a parse failure diagnostic through
  its default messenger; the loader's public result is still `Cancelled` and the diagnostic is documented.
- Bad / cost (`G4`): OCCT sees an I/O EOF rather than a cancellation status during the parse; the loader classifies
  the outcome with the range's cancellation after `ReadStream` returns, so a parse that genuinely ended at EOF with a
  concurrently requested stop is also reported as `Cancelled` (the caller asked to stop, so no solid is handed out).
- Trigger (when to reopen): OCCT exposes a progress-aware STEP parse hook, or the diagnostic becomes a user-facing
  problem that justifies a scoped OCCT messenger (not the global mute rejected above).

## Evidence

- Code: `src/loaders/brepio/src/BrepLoader.cpp` (`CountingStreamBuf`, `readStep`, `readStepAssembly`),
  `src/loaders/brepio/sdk/vine/brepio/BrepLoader.hpp`.
- Tests: `BrepIoTest.CancellingInsideTheStepParseStopsTheScanBeforeTheParseShareEnds` (`test_brepio`), covering
  `load()` and `loadAssembly()`; it asserts the stop is reached inside the parse share and no interior progress
  position is reported between the stop and the share end.
- Design: `../design/meshio-brepio-design.md` 2.7 / 3.1.4 / 5.2 / 5.3 / 6; `../memory/loaders.md`.
