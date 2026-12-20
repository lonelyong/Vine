# Bug: robotics IO warnings were written to a buffer nobody could read

- **Status**: Fixed (2026-12-17); `DeviceIOTest.ANonFatalLoadProblemReachesTheFrameworkLog` covers it.
- **Found**: 2026-12-17
- **Module**: `src/robotics/io`
- **Files**: `IoUtils.hpp`, `DeviceIO.cpp`, `WorkcellIO.cpp`, `XmlIOBase.hpp`

## Symptom and impact

Every `appendWarning(ctx.msgs, ...)` call collected non-fatal problems — an unsupported geometry tag, a skipped
material, a joint whose parent link is missing, a solver fallback — into a `ParseContext` / `ExportContext` that
died with the call. No public type or accessor exposed `msgs`, so the design's invariant "a non-fatal problem goes
into `msgs`" (`robotics-io-design.md` N4) could not be observed: a load with a dropped material or a solver fallback
was indistinguishable from a clean load.

## Root cause

The context buffer was written but never read; the stateless/reentrant IO design has no per-call return value for
warnings.

## Fix

`detail::flushWarnings()` emits each collected warning line through the framework log (`VN_LOGW`) at the end of
`DeviceIO::parseDeviceXml`, `DeviceIO::savePkg(Device, Vfs&)` and `WorkcellIO::loadVfs` /
`WorkcellIO::exportToVfs`. The IO stays stateless (the log is the existing application-wide channel; products
already install a sink and filter by level) and the context buffer is now read.

## Verification

- `DeviceIOTest.ANonFatalLoadProblemReachesTheFrameworkLog`: loads the two-joint fixture whose metadata records
  `iksolver="Pieper"`; with a function sink installed on the default logger, the fallback warning naming the
  iterative solver is captured.

## Design constraints

- `G4`: a documented warning channel must have a reader; a buffer that dies with the call is a silent drop.
- `G7`: the application's logging module is the one channel it already configures; no new per-call callback or
  options structure is needed.
