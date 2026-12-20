# ADR-2026-12-01: the model-viewer product becomes MeshStudio

- Status: accepted
- Date: 2026-12-01
- Related: `../design/appfw-app-hosts.md`, `../design/appfw-plugin-system.md`, `../backlog/appfw-app-info.md`

## Background

The product is currently named `model-viewer`, but its intended scope includes mesh inspection and future processing workflows such as format conversion and simplification. The old name constrains the product to viewing. The exact name `MeshLab` was not selected: it is already the name of an established mesh-processing product, and its official site identifies the name as a CNR-owned trademark.

The repository's product root owns its plugin domain, and the product ID also scopes installed plugin registrations and disabled-plugin preferences. A rename is therefore an identity change, not just a window-title edit.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `model-viewer` | No path or product-domain change | Misstates the intended product scope and leaves the product's public identity narrower than its planned features |
| B. Rename the product to `meshstudio` (chosen) | Names the mesh inspection/processing product without using the exact MeshLab name; product ID, directory and executable can agree | Changes the product plugin root and product-scoped preference key; broad source, test and documentation references move |
| C. Rename it to `meshlab` | Familiar and concise | Collides with the existing MeshLab product name and its declared trademark; rejected absent authorization |

## Decision

Rename the product root and product ID to `meshstudio`, with the display name `Vine Mesh Studio`. Rename its product plugin and C++ namespace to `meshstudio`, and name the executable `meshstudio`. Preserve the plugin UUID because the plugin remains the same logical plugin. Keep domain types such as `ModelDocument` and `ModelRenderView`: they describe model/document and rendering responsibilities, not the product identity.

Add `src/apps/brepstudio/` as an independent product root with ID `brepstudio`, and retain the existing `robotstudio` root. These roots contain no front ends or plugins yet.

Keep `AppConfig::name = "Vine"`; the common data directory, configuration and shared plugin registrations therefore do not move. This is a pre-release rename: old files under the former product-scoped paths and the former `plugins.disabled.model-viewer` preference are left untouched and are not migrated automatically. No directory or preference is deleted by this change.

## Consequences

- Good: the product name can cover viewing and future mesh-processing work without confusing it with the existing MeshLab product.
- Good: product ID, source root, executable name, plugin short name and namespace now share the `meshstudio` spelling.
- Bad / cost: an existing installation under the old product ID will not discover its old product-scoped plugin bundles or registrations through the new ID. Its old disabled-plugin preference is also no longer consulted. This is accepted for the pre-release identity change; migration would require a separately specified precedence rule if an old and new key both exist.
- Bad / cost: the product/plugin ABI is not changed, but every source target and test that names the old product/plugin target must be rebuilt from the renamed build graph.
- Trigger (when to reopen): before an external release, if users already have product-scoped plugin installs or preferences under the old ID; define an explicit migration and conflict rule then.

## Evidence

- `src/apps/model-viewer/CMakeLists.txt`, `src/apps/model-viewer/gui/CMakeLists.txt`, and `src/apps/model-viewer/plugins/model_viewer/CMakeLists.txt`: former product root, executable and product plugin.
- `src/apps/common/vine/apps/ProductIdentity.hpp`: process identity and product identity are separate; `AppConfig::name` remains the shared data-directory identity.
- `src/fw/appfw/src/PluginManager.cpp`: product registrations are under `products/<product_id>/installed.d`; the built-in product plugin root is also keyed by product ID.
- `src/fw/appfw/src/PluginManager.cpp` and `src/fw/appfw/sdk/vine/appfw/PluginLoadContext.hpp`: product disable preferences are ID-scoped; plugin data is keyed by `PluginInfo::name`.
- `scripts/check_product_ids.py`, `tests/test_gui/ProductLayout.cmake`, and `tests/test_gui/CMakeLists.txt`: product IDs, executable names and plugin destinations are pinned by gates/tests.
- [MeshLab official site](https://www.meshlab.net/): identifies MeshLab as an established mesh-processing system and states that the name is a CNR-owned trademark.
- [MeshLab official repository](https://github.com/cnr-isti-vclab/meshlab): confirms the project and its mesh-processing scope.
