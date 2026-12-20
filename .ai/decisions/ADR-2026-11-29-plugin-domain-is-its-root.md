# ADR-2026-11-29: a plugin's domain is its root

- Status: proposed (accepted when `appfw-app-hosts.md` leaves draft)
- Date: 2026-11-29
- Related: `../design/appfw-app-hosts.md`, `../design/appfw-plugin-system.md`, `../design/app-vntest-cli.md`

## Background

The plugin manager has one built-in root (`PluginManager::builtInPluginDirectory()`, `plugins/vine`) and one set of `installed.d` registrations. `PluginScope` records where a plugin came from (`BuiltIn`, `User`, `AllUsers`), and a built-in plugin wins over an installed copy. `VN_APP_TARGET` ties the build/install directory to one executable.

That model cannot express two products:

- A cross-app plugin (for example `app_shell`, `model_viewer` or `gfx_backend_vk`) is one artefact that every product should discover; a second product must not need a copy.
- A product-private plugin should be invisible to every other product; a shared root makes it visible and leaves "invisible" to policy or a naming convention.

The missing fact is not a host capability and not an install scope. It is the **domain** a plugin belongs to: shared by all products, or owned by one product. The domain has to be discoverable before `load()`, because a product must not even see another product's private plugin.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Copy every plugin into each product | No manager change | Duplicated installs and drift; a cross-app plugin is not shared, it is copied; updates multiply |
| B. One flat root + an app list in `PluginInfo` | One location; a plugin can name several apps | A manifest list that changes with every product; a product still discovers a plugin it must ignore; a shared plugin becomes coupled to app names |
| C. Shared root + product root, domain as a tie-breaker (chosen) | A cross-app plugin installs once; a product plugin is invisible by location; no manifest list; deterministic precedence; the existing built-in-wins rule is preserved | A product id, a second root, a precedence rule and a cross-domain dependency rule |
| D. Product id in plugin metadata | A flat root is enough | A shared plugin would name a product, coupling it to one app; the product id becomes a second source of truth |

## Decision

Adopt C.

- `PluginDomain { Shared, Product }` is separate from `PluginScope` (install location). A plugin's domain is derived from the root it was found in; `PluginInfo` carries neither a domain nor an app list. "Shared" means one installed artefact and one discovery domain, not one process instance; each product loads its own module copy.
- `AppConfig::product_id` is a stable, lower-case, path-safe id (`vine`, `vine-cli`). The product root exists only when the id is non-empty.
- Built-in roots: shared `<prefix>/plugins/vine`; product `<prefix>/plugins/vine/apps/<product_id>`.
- Registration roots: shared `installed.d`; product `apps/<product_id>/installed.d`. `installPlugin(path, scope, domain)` writes the matching root; `uninstallPlugin` takes the same domain.
- Discovery compares the existing install order first (`BuiltIn` > `User` > `AllUsers`), then the domain (`Product` > `Shared`) within that scope. The first candidate for a plugin name wins; a lower-precedence copy is `Shadowed`, with `shadowed_by` naming the winner. This preserves the existing invariant that an installed copy never overrides a built-in.
- A shared plugin's dependencies resolve only in the shared domain. A product plugin resolves product first, then shared. A shared plugin whose dependency is product-only is `BlockedByDependency` with a cross-domain detail.
- CMake: `vn_add_product(TARGET GUI|CONSOLE ID <product_id>)` sets `VN_PRODUCT_ID`; `vn_add_plugin(<target> <short_name> [PRODUCT <product_id>])` is the one plugin entry point: without the keyword the artefact is shared, with it the artefact is installed under the product root. The same keyword fixes the install destination and the RUNPATH depth. `VN_APP_TARGET` is removed.

## Consequences

- Good: a cross-app plugin is installed once and discovered by every product; a product plugin is invisible to other products by location; the precedence is deterministic and reportable; no app list grows in `PluginInfo`.
- Good: a product can override a shared plugin at the same install scope (a product built-in over a shared built-in; a product user plugin over a shared user plugin) without changing other products; the shared copy is still used elsewhere, and an installed copy still never overrides a built-in.
- Bad / cost: a product id must be set consistently in the build and in the app; a mismatch leaves the product root unscanned.
- Bad / cost: a product root sits one level deeper than the shared root, so a product plugin's RUNPATH needs one more `../`; deriving the root, the install destination and that depth from the one keyword keeps the arithmetic in a single place instead of a second function.
- Bad / cost: a product override must keep the dependency contract of the shared plugin it shadows; an incompatible replacement needs a new name.
- Bad / cost: relocation is visibility, not portability. Moving a product plugin into the shared root does not supply its product-only dependencies or services; it remains blocked or fails to load. A shared plugin is the portable artefact.
- Bad / cost: disabling a shared plugin through the shared `plugins.disabled` preference affects every product. A per-product preference is backlog if a consumer needs it.
- Trigger (when to reopen): a product needs a plugin that depends on a product-only service but must also be visible to another product, or a per-product enable preference becomes necessary. Add a typed domain field or a per-product preference; do not put an app list in `PluginInfo`.

## Evidence

- `PluginManager.hpp` defines `PluginScope` as `BuiltIn` / `User` / `AllUsers` and documents that a built-in plugin wins over an installed copy; there is no shared/product distinction.
- `PluginManager.cpp` discovers from `builtInPluginDirectory()` plus the registration directories; a second product has no root of its own.
- `VinePluginHelper.cmake` uses `VN_APP_TARGET` to compute the output and install directory - the location is tied to one executable.
- `app_shell`, `model_viewer`, `demo_plugin` and `gfx_backend_vk` are cross-app artefacts; `app_shell` in particular must load in the console product.
- `PluginManagerDialog` already lists every candidate; the domain/scope columns are the reporting surface for the new rule.

## Amendment 2026-11-30

The layout is flat below the framework root, and the decision above is unchanged in substance: a plugin's domain is still
its discovery root and still one directory level, so the same one-level scan keeps a product root out of the shared
discovery.

- Roots: the shared root stays `<prefix>/plugins/vine` (`<exe>/plugins/vine` on Windows/macOS), and a product root is
  `plugins/vine/<product_id>`. The `products` segment the first version added is gone: one application ships one plugin
  tree, so it named something the parent directory already said, and it pushed every versioned path one segment deeper.
- `vine` stays, and for a concrete reason rather than symmetry: on Windows `windeployqt` deploys Qt's own plugins into
  `<exe>/plugins/<category>`, so the plugin container has a second tenant and the framework must keep its own
  subdirectory.
- The product root now shares its directory with plugin modules and with the private directories `<root>/<short_name>/`
  (`appfw-plugin-system.md` 2.6), so the two namespaces can meet. The build refuses a product id that equals a plugin's
  short name (`vn_add_product()` / `vn_add_plugin()`), which is what makes the flat product root safe - an extra
  directory is no longer what keeps them apart.
- The data directory keeps a per-product folder, `<data>/products/<product_id>/{plugins,installed.d}`: there the id
  would otherwise compete with `config/`, `logs/`, `plugin-data/`, `plugins/` and `installed.d/`, and that folder holds
  a pair of roots rather than a subdirectory of one.
- Names: the examples in the decision above (`vine`, `vine-cli`) are the ids of the time. The tree now ships `vntest`
  (GUI) and `vntest-cli` (console) as one product with one id, and `model-viewer` as a second; the rule is unchanged.
  Why, and what happens to the executable name, is `ADR-2026-11-30-the-host-is-a-test-harness.md`.

Git keeps the original text; the decision is not reversed.
