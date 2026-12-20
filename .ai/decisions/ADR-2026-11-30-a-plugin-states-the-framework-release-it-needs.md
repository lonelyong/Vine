# ADR-2026-11-30: a plugin states the framework release it needs

- Status: accepted
- Date: 2026-11-30
- Related: `../design/appfw-plugin-system.md` (§2.9, F11, C13, R12, N17, 6.7, D16, T15, §9.3), `../design/appfw-app-hosts.md` (§9.2, §9.3), `../backlog/appfw-cli.md` (was T6)

## Background

A plugin and a host meet through one handshake, `PluginAbi`: an integer ABI revision that moves only when the binary
layout or an entry point changes. Everything else a release adds - a new function or overload, a new non-virtual member,
a fixed behaviour behind an unchanged signature - leaves that integer alone, deliberately: forcing every plugin to
rebuild for every release would destroy the point of a stable ABI.

Two plugin requirements are therefore invisible to it:

1. **A newer API.** The plugin links a symbol this host does not export. Discovery reads the metadata blob and reports
   the plugin as fine; the failure surfaces at `dlopen` as `undefined symbol` - late, and only after the listing already
   said the plugin was usable.
2. **Newer behaviour.** A fix changes what an existing API does. No symbol differs, the plugin loads, and it misbehaves
   in a way nothing reports.

The version facts that already exist answer other questions: `PluginAbi::framework_version` is the release the library
was *built against* (diagnostic), and `PluginInfo::version` is the plugin's own version. Neither is "the release this
plugin needs". `backlog/appfw-cli.md` T6 held this as the item to do when a plugin needed a framework behaviour the ABI
revision cannot express.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Derive the floor from `PluginAbi::framework_version` (host >= the release the plugin was built with) | No declaration, no new field | Forbids a plugin built with 1.2 that uses only 1.0 APIs from running on a 1.0 host; states the build fact, not the need; cannot express a lower floor when the author knows better |
| B. Bump `VN_APPFW_PLUGIN_ABI_VERSION` for every API addition | No new concept | Every plugin rebuilds on every release, and the revision stops meaning "binary incompatible"; the stable-ABI promise is gone |
| C. A declared floor in `PluginInfo`, carried by the metadata blob, validated at compile time (chosen) | One statement, one owner, decided before the module is mapped; the author can state a lower floor than the build | `PluginInfo`'s layout is part of the plugin ABI, so the field is a 15u bump and one more macro argument; a wrong floor is the author's to get right |
| D. No check; document "rebuild plugins whenever the framework moves" | No code | Does not answer out-of-tree plugins, which are the reason the question exists; the late `dlopen` failure and the silent misbehaviour stay |

## Decision

Adopt C.

- `PluginInfo` gains `String min_framework_version`, a release version (`MAJOR.MINOR.PATCH[-PRERELEASE]`) on the
  `VN_APPFW_VERSION` axis. It sits beside the plugin's own version and before the description.
- `VN_DECLARE_PLUGIN` takes it after the plugin version. Because that macro's arguments are constant expressions, the
  header validates the literal with a `static_assert`: a floor that is not a version is a build error, not a plugin the
  host has to refuse at run time. `VN_DECLARE_PLUGIN_DYNAMIC` keeps the same argument and is checked when the module is
  loaded.
- The metadata blob carries the field (format 2u), so discovery refuses a plugin this host cannot serve from the module
  file alone - the rule the ABI revision already follows (§2.8).
- The manager asks one question in one place: `pluginFrameworkRefusal()`, used by `queryLibrary()` (the mapped module)
  and by `collectCandidates()` (the blob). An older host, an empty floor and a floor that is not a version all produce
  an `Unavailable` entry whose `detail` names both sides; the row is listed under the file stem and claims no plugin
  name, so it cannot shadow a working copy in a lower-precedence root - the shape the ABI refusal already uses. A host
  whose own `VN_APPFW_VERSION` is not a version warns once and admits the plugin.
- Precedence follows SemVer 2.0 (`detail::compareFrameworkVersions`): numeric core first, a prerelease before its
  release, numeric identifiers before alphanumeric ones, build metadata ignored. One `constexpr` implementation serves
  the compile-time check and the runtime comparison.

## Consequences

- Good: the failure mode moves from a late `dlopen` error (or silent misbehaviour) to one listing row with an
  actionable sentence - and from "after the static initializers" to "before the module is mapped" whenever a blob exists.
- Good: the answer is one fact in one place. The ABI revision keeps its single meaning, the built-with version stays
  diagnostic, and the plugin's own version is untouched.
- Bad / cost: `PluginInfo`'s layout change is a plugin ABI bump (14u → 15u) and an argument-count change, so every plugin
  is rebuilt; a module built against 14u is refused by the handshake (it cannot declare a floor at all).
- Bad / cost: a floor that is too low is not caught - the plugin is the authority on what it needs, and "declare the
  release that introduced what you use" is the author's discipline. The tests pin the mechanism, not every author's
  judgement.
- Trigger (when to reopen): a plugin needs an **upper** bound ("does not work on 2.x"), or the floor must differ per host
  rather than per plugin (a per-host deployment, today a packaging case).

## Evidence

- `src/fw/appfw/sdk/vine/appfw/Plugin.hpp`: `PluginInfo::min_framework_version`, `VN_APPFW_PLUGIN_ABI_VERSION` 15u,
  `kPluginInfoBlobVersion` 2u, `detail::parseFrameworkVersion()` / `compareFrameworkVersions()` / `isFrameworkVersion()`.
- `src/fw/appfw/src/PluginManager.cpp`: `pluginFrameworkRefusal()`, called by `queryLibrary()` and `collectCandidates()`.
- `tests/test_appfw/PluginMetadataBlobTest.cpp`: `AFutureFrameworkBlobIsRefusedWithoutLoadingTheModule` (its fixture
  aborts when mapped, so a fallback to `dlopen` would abort the suite) and `AModuleWithoutABlobIsRefusedByItsFrameworkFloor`.
- `tests/test_appfw/PluginFrameworkVersionTest.cpp`: the grammar and the SemVer §11 precedence chain.
