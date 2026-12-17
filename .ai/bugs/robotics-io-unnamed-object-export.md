# Bug: workcell export of an unnamed object wrote an unloadable package

- **Status**: Fixed (2026-12-17); `WorkcellIOTest.AnUnnamedObjectIsRefusedInsteadOfLost` covers it.
- **Found**: 2026-12-17
- **Module**: `src/robotics/io`
- **Files**: `WorkcellIO.cpp`

## Symptom and impact

`Workcell::addObject()` accepts an unnamed object (an empty name is a legal workcell object name; the product's
add-coordinate command refuses one). `WorkcellIO::exportObject()` then wrote `<obj name="">`, and
`WorkcellIO::parseObject()` refuses an empty `name` attribute (`<obj> requires type and name attributes`). The
export succeeded and produced a package that could not be loaded back — a silent data-loss path.

## Root cause

The writer checked the unnamed *mount frame* but not the unnamed *object*, although the format references every
object by name and the parser already requires a non-empty name.

## Fix

`WorkcellIO::exportObject()` now throws `std::runtime_error` when `obj.name().empty()`, matching the existing
unnamed-mount-frame refusal. The workcell model still accepts unnamed objects (the product decides names).

## Verification

- `WorkcellIOTest.AnUnnamedObjectIsRefusedInsteadOfLost`: a workcell with one unnamed `RigidObject` makes
  `WorkcellIO::savePkg` throw.

## Design constraints

- `G4`: the format's required attribute and the parser's validation are one rule; the writer cannot emit a package
  the reader refuses.
- `G10`: refusing the export is cheaper than writing a file the next load rejects.
