# ADR-2026-11-30: a plugin's metadata is read from the module file, not by running it

- Status: accepted
- Date: 2026-11-30
- Related: `../design/appfw-plugin-system.md` (§2.8, F1, §6.6, N15, D12–D14, T13), `../design/appfw-app-hosts.md` (§6.1, §9.2), `../backlog/appfw-cli.md` (was T4)

## Background

Discovery answered "what is this plugin" by `dlopen`ing it: `PluginManager::queryLibrary()` maps the module, resolves
`vinePluginAbi()`, compares the revision, then resolves `vinePluginQuery()` and reads `PluginInfo`. Every fact about a
plugin was therefore behind a mapping, with three consequences that are not the same severity:

1. A plugin whose static initializer assumes another host **aborts the process** while a console host is only listing it
   (`appfw-app-hosts.md` §6.1). The documented answer was "keep static initialization pure"; when a plugin cannot, the
   caveat deferred it to a packaging case, with no mechanism behind it.
2. An **ABI-incompatible** module runs its initializers *before* the handshake refuses it - the guard came after the
   thing it guards.
3. Discovery cost is one load plus two symbol resolutions per module, paid even by `--list-plugins`.

The trigger for `backlog/appfw-cli.md` T4 was exactly "a plugin's static initializer cannot be made host-neutral, or
discovery cost becomes measurable".

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Sidecar file (`<module>.json`) generated at build time | Discovery reads a file; the module stays untouched | Identity becomes two artefacts that can drift; install must copy it; generating it means `dlopen`ing the fresh module **at build time**, which breaks cross-compilation; it is the "second copy of one fact" the source tree had just been made to obey (G1) |
| B. Declare the metadata in CMake, generate header + sidecar | One source, derived twice | Moves a plugin's identity out of its own code into a build script, adds generation order to every plugin including out-of-tree ones, and buys nothing the macro cannot do; the C++ still has to be the place a plugin states who it is (G7: the complexity moves onto every author) |
| C. Parse the container to find a named metadata section | Single artefact | Three container parsers (ELF/PE/Mach-O) plus a section-name rule per format, for the same result; `strip` and packers remain the same risk (G10) |
| D. Keep loading the module; rely on static-initialization discipline | No code | Does not answer the trigger; the failure is a process abort in someone else's host |
| E. A metadata blob inside the module, found by a bounded magic scan (chosen) | One artefact, no staleness, no install change, no ABI bump, no platform code | A scan per module; a stripped or packed module loses the blob and falls back to loading; the macro's metadata must be a constant expression |

## Decision

Adopt E.

- `VN_DECLARE_PLUGIN` writes the metadata a second time, as a pointer-free blob into the module's read-only data: magic,
  blob-format version, the plugin ABI revision, payload size, payload CRC-32, then the UUID text, the framework version,
  `PluginInfo`'s strings in its own order and the dependencies. Writer and reader live in the same SDK header, so the
  two encodings cannot disagree about a field.
- Discovery reads the blob from the file (`findPluginInfoBlob()` scans; `parsePluginInfoBlob()` decodes) and does not
  map the module. The container format is deliberately not parsed: one scan works on ELF, PE and Mach-O alike, and the
  format version plus the CRC turn a false hit into a rejection rather than a misread.
- An ABI revision read from the blob that differs from the host's is refused **without mapping the module**, using the
  same wording `queryLibrary()` produces.
- The blob is an index, never the authority: `vinePluginAbi()` and `vinePluginQuery()` stay the entry points, the ABI
  revision does not move, and at load the manager asks the library again and reports a disagreement with the library
  winning - the rule an `installed.d` registration already follows.
- A module with no readable blob (older build, third-party build, `strip`, a packer, an unreadable or oversized file) is
  discovered by loading it, exactly as before. `VN_DECLARE_PLUGIN_DYNAMIC` is the spelling for metadata that cannot be a
  constant expression; the in-tree fixture whose description is built from what it links is the first consumer.

## Consequences

- Good: discovery is host-neutral **by construction**. The new `PluginMetadataBlobTest` fixture aborts in its static
  initializer and is listed without the process dying - and it dies loudly (the test binary aborts) if the
  implementation ever falls back to `dlopen` for it.
- Good: an incompatible module is refused from its bytes, so it cannot run any code on a host that will not load it.
- Good: no second artefact, so nothing to copy, install, uninstall or keep in step; `strip`/packers degrade to the old
  path instead of failing.
- Bad / cost: every module is scanned once per discovery pass (already limited to plugin locations and sorted); a
  module up to 64 MiB is read, and larger files are treated as "no blob".
- Bad / cost: the macro's metadata must be constant expressions. A plugin that builds its description at run time must
  use `VN_DECLARE_PLUGIN_DYNAMIC` and stays on the old path - a source-level distinction an author has to make
  consciously.
- Bad / cost: retention of the constant depends on the toolchain (`__attribute__((used))`, `__declspec(allocate)`); the
  framework's build enables no section GC, and the blob's presence is pinned by a test on each platform rather than
  assumed.
- Bad / cost: a module built with a toolchain that drops the section silently loses the benefit (never correctness).
- Trigger (when to reopen): a module that must be discoverable without loading it appears in a form that cannot carry
  read-only data (a packed installer format). Then the packaging layer must supply the metadata, and the sidecar (A)
  becomes the only option left.

## Evidence

- `PluginManager.cpp` `queryLibrary()` (before this ADR): `DynamicLibraryLoader::load()` first, then the handshake, then
  the metadata query - the order that runs a plugin's initializers before any check.
- `appfw-app-hosts.md` §6.1: the abort is documented, and "how to prevent it" had no mechanism.
- `scripts/` and `cmake/` gained nothing: the blob is written by the plugin's own compilation, so `vn_add_plugin` and
  every existing build stay unchanged.
- `tests/test_appfw/PluginMetadataBlobTest.cpp`: the four cases that only this design can pass (list a module whose
  initializer aborts, refuse ABI 999 from the bytes, decode the declared fields, fall back when the blob is damaged).
