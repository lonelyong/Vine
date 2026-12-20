# Bug: a device saved from a non-millimetre file is rescaled again on reload

- **Status**: Fixed (2026-12-02); `DeviceIOTest.MetreFileLoadsInMillimetresAndWritesTheUnitItStates` and `DeviceIOTest.MetreMeshFollowsTheUnitOnLoadAndExport` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/io`
- **Files**: `DeviceIO.cpp`, `XmlIOBase.cpp`, `DeviceIO.hpp`

## Symptom and impact

Loading a file that declares `length_unit="m"` scales all lengths into in-memory millimetres
(`×1000`). Saving the device writes the same numeric lengths back with the same `"m"` tag, because
the export path never applies an inverse scale. A second load scales them again: every length,
pose translation, shape dimension and scanner distance becomes 1000× too large. The documented
`SaveOptions` target unit does not exist either.

## Root cause

The load path sets the scaling explicitly:

```182:185:src/robotics/io/src/DeviceIO.cpp
    // Length scale: file unit -> in-memory mm.
    const double file_value      = meta.length_unit == workcell::LengthUnit::Meter ? static_cast<double>(workcell::LengthUnit::Meter)
                                                                                   : static_cast<double>(workcell::LengthUnit::Millimeter);
    ctx.options.len_unit_scaling = static_cast<double>(workcell::LengthUnit::Millimeter) / file_value;
```

The export path discards the options and creates a default context:

```337:342:src/robotics/io/src/DeviceIO.cpp
void DeviceIO::savePkg(const workcell::Device& dev, vn::io::Vfs& vfs, const SaveOptions& options)
{
    (void)options;
    ExportOptions opts;
    ExportContext ctx(opts);
```

`exportPose` ignores its context entirely (`XmlIOBase.cpp:285-297`), no export helper reads
`ctx.options.len_unit_scaling`, and `exportDeviceMetadata` still writes the device's original unit
(`XmlIOBase.cpp:723`). `SaveOptions` is an empty struct (`DeviceIO.hpp:38-41`), while
`.ai/design/robotics-io-design.md:175-176` specifies `source_len_unit` / `target_len_unit`.

Scanner intrinsics have the same asymmetry: `near`/`far` and `min_dof`/`max_dof`/`measure_dist`
are scaled on load (`DeviceIO.cpp:241-242,259-261`) but written raw (`DeviceIO.cpp:403-404,419-421`).

## Suggested fix

Give `SaveOptions` a `target_len_unit`, derive `ExportOptions::len_unit_scaling` from it, and apply
that scale in `exportPose`, geometry export and the scanner length fields. Write the same unit that
the exported numbers use. Add the inverse-scale assertion to the round-trip test.

## Verification plan

- `m` file → load → save → load: all poses, box/sphere dimensions and scanner distances equal the
  original in-memory values.
- `mm` file round-trip remains byte-comparable in length values.
- `SaveOptions{ target_len_unit = Meter }` writes numbers in metres and tags the file `m`.

## Design constraints

- `G4`: a serialization contract whose unit tag does not match its numbers has no clear meaning.
- `G6`: load and export must apply the same unit rule in opposite directions.
