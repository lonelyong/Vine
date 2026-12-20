# Bug: workcell export writes one device package per instance instead of one per definition

- **Status**: Fixed (2026-12-02); `WorkcellIOTest.TwoInstancesShareOneDeviceDefinitionPackage` and `WorkcellIOTest.TwoDifferentDefinitionsWriteTwoPackages` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/io`
- **Files**: `WorkcellIO.cpp`

## Symptom and impact

The IO contract says a device definition is written once and several `<obj>` instances reference the
same `file` (`.ai/design/robotics-io-design.md:202,217`, `N3` at `:227`). `exportDevice` instead
names the package after the **instance** and writes it unconditionally for every object. Two
instances of one device definition produce two packages; the definition identity (`Device::filePath`)
is ignored, so the exported workcell no longer expresses "one file, several instances".

## Root cause

```196:211:src/robotics/io/src/WorkcellIO.cpp
void WorkcellIO::exportDevice(ExportContext& ctx, const workcell::Device& dev, tinyxml2::XMLElement* xe)
{
    const String                rel      = String(u8"devices/") + dev.name() + String(u8".vdevpkg");
    const std::filesystem::path dev_path = ctx.vfs_dir.empty() ? detail::vfsPath(rel) : ctx.vfs_dir / detail::vfsPath(rel);
    ...
    device_io.savePkg(dev, inner);
    ...
    if (ctx.vfs->addFile(dev_path, zip_bytes.value()) != vn::io::IoError::Ok) {
```

There is no dedup set and no use of `dev.filePath()`. Multiple instances with the same definition
name would also collide on `addFile` with `AlreadyExists`.

## Suggested fix

Key emitted packages by definition identity (`filePath()` when present, otherwise a hash of stable
definition content), keep a per-export map from that key to the virtual path, and let every `<obj>`
set `file` to the shared path. Instance-specific attributes (`home`, `q`, `resolutions`, pose)
stay on the `<obj>`.

## Verification plan

- Export a workcell with two instances of the same loaded device: the package contains one
  `devices/*.vdevpkg`, both `<obj>` entries point at it, and reloading preserves both instances'
  distinct poses/home values.
- Export two genuinely different definitions: two packages are written.

## Design constraints

- `G1`: the definition has one on-disk identity, not one per instance.
- `G4`: `C2` / `N3` in the design doc are promises about the file format; the writer must keep them.
