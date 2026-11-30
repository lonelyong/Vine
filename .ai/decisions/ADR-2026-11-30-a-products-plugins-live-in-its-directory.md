# ADR-2026-11-30: a product's plugins live in the product's tree

- Status: accepted
- Date: 2026-11-30
- Related: `../design/appfw-app-hosts.md` (§2.10, §2.16, F8, T34), `../design/appfw-plugin-system.md` (§2.6, §2.7, D11), `../design/app-vntest-cli.md` (§2.1, F1), `ADR-2026-11-29-plugin-domain-is-its-root.md`, `ADR-2026-11-30-the-host-is-a-test-harness.md`

## Background

`ADR-2026-11-29` decided where a plugin is *discovered and installed*: the shared root `plugins/vine` or a product
root `plugins/vine/<product_id>`. It did not decide anything about the *source* tree, and the source tree kept the
layer split: every application under `src/apps/`, every plugin under `src/plugins/`, and a product plugin naming its
owner with `PRODUCT <product_id>` in its own `CMakeLists.txt`.

That leaves one fact with two homes and no way to compare them:

- `src/apps/vntest/CMakeLists.txt` declared `vn_add_product(VnTest GUI ID vntest)`.
- `src/plugins/demo_plugin/CMakeLists.txt` declared `vn_add_plugin(... PRODUCT vntest)`.
- `cmake/VinePluginHelper.cmake` documents the consequence in its own words: "the helper cannot compare them because
  a plugin directory is configured outside the product's CMake scope".

Because `src/CMakeLists.txt` configured `plugins` before `apps`, not even a configure-time "does this product exist"
check was possible: at the moment the plugin was configured, no product had been declared. The two failure modes are
both silent at run time - a misspelled `PRODUCT` installs the plugin into a root nobody scans, and a product id equal
to a plugin's short name turns a product root into that plugin's private directory (`appfw-plugin-system.md` 2.7).

A second, smaller cost is a reader's: `src/apps/vntest/` shows a front end with no plugins, and `src/plugins/` shows
plugins with no owner. "These plugins belong to the test harness" is written in a build argument in another directory.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep the layers and the `PRODUCT <id>` literal | No change; a plugin can be configured anywhere | The ownership is a string in a directory that does not own it, and no call can compare it with the product's own id; the tree never shows the composition (G1, G5, G12) |
| B. Keep the layers, reference the owner by target (`PRODUCT_OF VnTest`) | One literal instead of two; a typo becomes a configure error | A product's content still sits in a layer directory, so a reader cannot see the composition; a renamed or removed target breaks the reference at a distance (G5, G12); the plugin's domain is then derived from another target's properties, which the plugin helper deliberately does not do (it may not be configured at all) |
| C. One product root per product, id inherited (chosen) | The directory states the ownership; neither the front end nor the plugin repeats the id; one statement of the id per product; a product's content changes next to that product | A helper (`vn_begin_product`), a move of every product plugin, and a gate rule for the literals that remain outside roots |
| D. Rename `src/apps` to `src/products` and adopt C | A name that says "composition" instead of "executable" | `src/apps` already *is* the product axis - the helper, `check_product_ids.py` and three design pages say so; the rename states no new fact (G6, G8) |

## Decision

Adopt C.

- A product root is one source directory, `src/apps/<product_id>/`, holding that product's front ends and its content
  plugins in `plugins/<short_name>/`. Shared plugins stay in `src/plugins/<short_name>`, so the source split is the
  installed split (`plugins/vine` versus `plugins/vine/<id>`), one directory level per domain.
- `vn_begin_product(<product_id>)` (new, `cmake/VineProductHelper.cmake`) is the one statement of a product's id. It
  refuses an empty or non-path-safe id, an id equal to a plugin's short name, an id already declared, a nested root,
  and a directory whose name differs from the id; it records the id (so `vn_add_plugin` can run the reverse check) and
  hands it to the subtree as `VN_PRODUCT_ID`.
- `vn_add_product(<target> GUI|CONSOLE [NAME <exe>])` inherits that id. `ID` survives for a caller outside a root (a
  single-file host, an out-of-tree application) and is refused when it disagrees with an enclosing root.
- `vn_add_plugin(<var> <short_name>)` inherits `PRODUCT` the same way, and refuses a `PRODUCT` that disagrees with an
  enclosing root. `PRODUCT` survives for the two callers that have no root to inherit from: a test fixture
  (`tests/test_cli/product_plugin`), and a plugin built for a host that is not in this tree - an SDK vendor curve that
  must not need the host's build.
- `vn_add_product` no longer writes `VN_PRODUCT_ID` back with `PARENT_SCOPE`: nothing read it, and handing the id down
  is now `vn_begin_product`'s job. Two mechanisms for one job is the same defect as two literals (G1).
- Gate `check_product_ids` gains RULE 3: no `CMakeLists.txt` under `src/` may hand `PRODUCT <id>` to `vn_add_plugin`
  for an id a product root in this tree declares. That is what keeps the literals from coming back, without breaking
  the out-of-tree spelling.

## Consequences

- Good: a product-plugin typo is no longer expressible in the tree. The plugin's domain and the product's id are the
  same directory-scoped variable; a front end cannot publish an id different from the root it is installed under.
- Good: the source tree shows the deployment split. `src/plugins/` answers "what does every product load"; a product
  root answers "what is this product made of".
- Good: the plugin/product-id collision check now has both directions: `vn_add_plugin` compares a shared plugin's name
  with the registered product ids, and `vn_begin_product` compares a product id with the registered plugin names.
- Bad / cost: every product plugin moved (`demo_plugin`, `test_plugin` -> `src/apps/vntest/plugins/`, `model_viewer`
  -> `src/apps/model-viewer/plugins/`), and the two front ends of `vntest` moved under one root (`gui/`, `cli/`) -
  which renames source paths that design docs quote (`Sources:` lines and §10 reference blocks).
- Bad / cost: `src/apps` now mixes executables with plugin modules, so "one `src/` entry equals one kind of artefact"
  no longer holds. That rule was never stated; the layer directories (`base`, `fw`, `viz`, ...) keep it, and a product
  is the deliberate exception: it is a composition, not a layer.
- Bad / cost: a plugin that moves from a product's tree to the shared root (or back) changes its installed domain by
  being moved, which is the intent but also means a code move is a packaging change. `appfw-app-hosts.md` §6.20 still
  applies: relocation is visibility, not portability.
- Trigger (when to reopen): a product needs a plugin that is also another product's content (a shared artefact with
  per-product configuration). Then the plugin belongs in `src/plugins/` and the *configuration* is per product - do
  not give a product root a second plugin directory.

## Evidence

- `cmake/VinePluginHelper.cmake` (before this ADR): the `PRODUCT` documentation states the mismatch is unverifiable.
- `src/CMakeLists.txt`: `add_subdirectory(plugins)` precedes `add_subdirectory(apps)`, so a product id declared by an
  application did not exist yet when a plugin was configured.
- `src/apps/vntest/CMakeLists.txt` and `src/plugins/demo_plugin/CMakeLists.txt` (before this ADR): the same id written
  twice, in two directories, with no shared scope.
- `scripts/check_product_ids.py`: already scans a front end's own sources for a repeated id; RULE 3 extends the same
  principle to the plugin side.
- `tests/test_gui/CMakeLists.txt` includes `src/plugins/{demo_plugin,model_viewer}/src` directly, and those two
  include paths are the visible cost of the move.
