# Mesh Studio backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The product's current design is `../design/meshstudio.md`; the decision behind the two actionable items is
`../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md`.

## 1. Actionable Now (No Trigger)

### M1 Extract the product library `vn::MeshStudioCore`

The business (mesh operations + the model document) lives in the product's **content plugin**, header-only, so
nothing outside it can link the code and the suite compiles it a second time. The ADR decides where it belongs;
this item is the move.

Shape to land:

- `src/apps/meshstudio/core/` with `CMakeLists.txt`, `include/vine/meshstudio/MeshOperations.hpp`, <!-- drift-ok -->
  `include/vine/meshstudio/ModelDocument.hpp` and `src/MeshOperations.cpp`. <!-- drift-ok -->
  **`include/`, not `sdk/`**: the headers are an in-tree API with no compatibility promise, and
  `scripts/check_public_docs.py` treats every `src/**/sdk/**` header as one that does owe the documentation
  baseline. Choosing `sdk/` later is a deliberate promise, not a rename.
- Target `MeshStudioCore` (not `MeshStudio`: that is the GUI executable target, and `meshstudio` is the
  plugin target and the executable's output name), alias `vn::MeshStudioCore`.
  `add_library(... SHARED)`, `target_include_directories(PUBLIC include)`,
  `target_link_libraries(PUBLIC vn::Models vn::MeshIO vn::Appfw)`,
  `set_target_properties(... VN_HOST_SHIPPED ON FOLDER vine/apps)` and
  `install(TARGETS ... LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})`.
  It must **not** use `vn_add_library`: that helper means "framework SDK module" (installs headers into
  `include/`, appends to `VN_SDK_EXPORTED_TARGETS`), which would publish a product as part of the framework.
- Bodies move to `src/MeshOperations.cpp`; the header keeps the structs and the declarations. Keep one smooth <!-- drift-ok -->
  normal implementation (`smoothNormals`) exported from the library - the opener, the command and the clustered
  result call it.
- `src/apps/meshstudio/CMakeLists.txt`: `add_subdirectory(core)` before `gui`/`cli`/`plugins`.
  The plugin links `vn::MeshStudioCore` and loses `src/ops/`; includes become
  `<vine/meshstudio/MeshOperations.hpp>`.
- `tests/test_meshstudio`: link the library instead of adding the plugin's `src/` to the include path, and
  delete the "header-only so the suite can drive it" comment with the reason it states.
- `tests/test_gui`: it compiles selected product sources by path (`ModelPayload.cpp`, `MeshStudioRibbon.cpp`);
  `ModelDocument` now comes from the library, so point it at the library's include dir instead.

Acceptance: `ctest -R 'test_meshstudio|test_gui|test_cli|meshstudio'` green (`meshstudio_cli_convert_chain`
still writes fewer facets than its source had); `meshstudio-cli --list-plugins` still reports `meshstudio`
loaded (that is the RUNPATH proof the product root reaches `lib/`); gates green, with `check_product_ids`
confirming the new CMakeLists passes no `PRODUCT`, and `scripts/check_translations.py` unchanged (the move
adds no UI text).

Known traps: `vn_add_plugin` / `vn_add_library` glob their sources, so a new directory needs
`cmake -S . -B build` before the module can compile anything in it; the plugin target and the GUI executable
share an output name, so build the module by path (`plugins/vine/meshstudio/meshstudiod.so`), never by the
target name.

### M2 Take the unused `tp::argparse` target out of the build

`third_party/CMakeLists.txt` adds `argparse`; nothing links `tp::argparse`. The ADR states the rule (a
third-party parser may serve a `tools/` utility that boots no `CommandManager`; it may not become the product's
or the framework's grammar), so the tree should state no dependency it does not use: drop the
`add_subdirectory(argparse)` line and delete `third_party/argparse/` (git keeps it; re-adding is one commit).

Acceptance: configure + full build green, all gates green, and `grep -rn "tp::argparse"` finds nothing.

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| M3 | A flow composed of child commands | `executeChild(name, args, target)` (availability judged against the target the parent hands over), then a `batch` command whose steps are `open_mesh` / `simplify` / `generate_normals` / `export` themselves, so a batch run gets each step's declaration, history entry, progress and cancellation point; `convert` becomes the degenerate case | a second composition is asked for, or a batch run has to report per-step progress/history (today `convert` composes the operation layer and reports one outcome) | `../design/meshstudio.md` 2.7, `ADR-2026-12-01-meshstudio-business-is-a-product-library.md` |
| M4 | Edge-collapse simplification | Quadric-error decimation behind the same `ops::simplify(Model&, const SimplifyOptions&)` contract, replacing clustering | a caller needs an exact triangle budget, or a real model's cluster result is judged insufficient at the requested ratio | `../design/meshstudio.md` 2.9, 9.2 |
| M5 | `save` and undo, and a tighter `canClose()` | Write back to the document's source, snapshot before an Undoable command, and refuse closing a dirty document once there is somewhere for it to go | a write-back source is designed (today `export` writes a new file and a dirty document closes freely) | `../design/meshstudio.md` 9.2, `N5` |
