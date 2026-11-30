# ADR-2026-11-30: the installed host is a test harness

- Status: accepted
- Date: 2026-11-30
- Related: `../design/appfw-app-hosts.md` (§2.10, §2.11, §9.1), `../design/app-vntest-cli.md`, `../design/appfw-plugin-system.md`, `ADR-2026-11-29-plugin-domain-is-its-root.md`

## Background

The tree installs three front ends: a GUI application called `Vine`, a console one called
`vine-cli`, and a sample product called `model-viewer`. The GUI one carries the framework's own
name, and it is not an application anyone ships: it exists to start `app_shell`, the render
backend and the content plugins and to be looked at. Two consequences follow.

- A reader - and an AI assistant - cannot tell from the name whether `Vine` in a sentence means the
  framework (the libraries, the SDK) or an application built on it. Every document that says "run
  `Vine`" has to be interpreted from context.
- `demo_plugin` and `test_plugin` are the harness' content - a demo document and a probe plugin with
  the cancellable command the signal test uses - but they were installed into the shared root, so
  every product discovered them, including `model-viewer`, which has no use for either.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep `Vine` as the GUI application's name | No migration | The framework and its test host keep one name; `demo_plugin` / `test_plugin` stay visible to every product; a reader still cannot tell hard from app |
| B. Delete the GUI front end, keep `model-viewer` | One fewer product | The harness the appfw/graphics suites are written against disappears; `model-viewer` would have to grow the shell-level coverage it does not have |
| C. Rename the host to `vntest` / `vntest-cli` as one product, and scope the content plugins to it (chosen) | The names say what the host is for; the framework keeps its own name; content plugins belong to the product that uses them | An installed tree and a build tree move; the console front end can no longer have its own id |
| D. Rename the whole product family (`AppConfig::name = "vntest"`) | One consistent name everywhere | Moves every user's data directory and configuration, and makes the `model-viewer` product write into a test harness' folder; nothing about the naming problem requires it |

## Decision

Adopt C.

- **Names.** The GUI front end is target `VnTest`, executable `vntest`; the console front end is
  target `VnTestCli`, executable `vntest-cli`. `model-viewer` is unchanged. The process identity
  (`AppConfig::name = "Vine"`, the data directory, the plugin registrations, the user preference)
  is unchanged, so an existing installation keeps its configuration. The display names are
  `"Vine Test"` and `"Vine Test CLI"`.
- **One product, two front ends.** Both declare `vn_add_product(... ID vntest ...)`: the id selects
  the product plugin root `plugins/vine/vntest`, and a content plugin installed once serves both. The
  executable name is a front end's own fact, so `vn_add_product` gained `NAME` (defaulting to the id,
  then to the target name): `vn_add_product(VnTestCli CONSOLE ID vntest NAME vntest-cli)`.
  Rejected: a per-executable id (`vntest-cli`), which would need a second install of every product
  plugin and would leave `test_plugin` out of the console half.
- **Plugin domains.** `demo_plugin` and `test_plugin` are `PRODUCT vntest`; `app_shell` and
  `gfx_backend_vk` stay shared, because every product loads one shell and one render backend;
  `model_viewer` stays `PRODUCT model-viewer`.
- **The framework names no product.** Two appfw fallbacks printed a product name the framework does
  not own - `CliApplication`'s argv-less usage fallback (`"vine-cli"`) and `cliVersionText`'s
  empty-name fallback (`"Vine CLI"`). Both now use the host's `AppInfo::name`, and an unnamed host
  starts the version line at the version. The product name has one owner: the host.
- **Tests model the product.** A suite that drives the installed host has to declare the host's id,
  or its product plugins are invisible and the plugin cases skip silently. Both suites read it from
  the product target (`$<TARGET_PROPERTY:VnTest,VN_PRODUCT_ID>`, which `vn_add_product` publishes)
  instead of repeating the literal, and `findPluginLibrary()` looks in the shared root plus one level
  below it - the tree the host scans - rather than in the shared root only.

## Consequences

- Good: `vntest` says what the executable is, and `Vine` in a document means the framework. The
  content plugins are discovered only by the product that has content for them.
- Good: the two front ends of one product share the plugin tree, so a product plugin is installed
  once; the console half now sees exactly what the GUI half sees.
- Bad / cost: an installed tree and every path in the build tree move (`plugins/vine/vine-cli` and
  `plugins/vine/vine-cli/...` become `plugins/vine/vntest/...`, `bin/vine-cli` becomes
  `bin/vntest-cli`). A stale tree left behind keeps a second plugin root that the new binaries never
  scan, so it must be removed rather than migrated.
- Bad / cost: the GUI front end now declares an id, so its discovery scans one more directory and a
  plugin can be product-scoped for it. That is the price of the id being the product.
- Bad / cost: a product id and an executable name are now two arguments; the default keeps them
  equal, so the divergence exists only where a product really has two front ends.
- Trigger (when to reopen): a shipped application joins the tree - it takes its own product id and a
  name that is not `vntest`; nothing about it may reuse the harness' id.

## Evidence

- `src/apps/vntest/CMakeLists.txt`, `src/apps/vntest-cli/CMakeLists.txt`: `vn_add_product(... GUI ID
  vntest)` and `vn_add_product(... CONSOLE ID vntest NAME vntest-cli)`.
- `cmake/VineProductHelper.cmake`: `NAME`, the resolved `OUTPUT_NAME`, and the `VN_PRODUCT_ID` target
  property consumers read.
- `src/plugins/demo_plugin/CMakeLists.txt`, `src/plugins/test_plugin/CMakeLists.txt`: `PRODUCT
  vntest`; `src/plugins/app_shell/CMakeLists.txt`, `src/plugins/gfx_backend_vk/CMakeLists.txt`: no
  `PRODUCT`, so shared.
- `src/fw/appfw/src/cli/CliApplication.cpp` (`programName` takes the host's display name),
  `src/fw/appfw/src/cli/CliOptions.cpp` (`cliVersionText` names no product).
- `tests/test_gui/CMakeLists.txt`, `tests/test_cli/CMakeLists.txt`: `VN_TEST_PRODUCT_ID` from the
  product target; `tests/test_gui/test_gui.cpp`: `findPluginLibrary()` walks one level below the
  shared root.
- `tests/test_gui/ProductLayout.cmake`: the same pin for both products - a product plugin under
  `plugins/vine/<id>`, the declared executable name, the shared root intact.
