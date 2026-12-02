# Mesh Studio backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The product's current design is `../design/meshstudio.md`. The decisions behind its shape are
`../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md` (the library) and
`../decisions/ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` (structure, selection,
parameters, undo).

## Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| M3 | A flow composed of child commands | `executeChild(name, args, target)` (availability judged against the target the parent hands over), then a `batch` command whose steps are `open_mesh` / `simplify` / `generate_normals` / `export` themselves, so a batch run gets each step's declaration, history entry, progress and cancellation point; `convert` becomes the degenerate case | a second composition is asked for, or a batch run has to report per-step progress/history (today `convert` composes the operation layer and reports one outcome) | `../design/meshstudio.md` 2.7, `ADR-2026-12-01-meshstudio-business-is-a-product-library.md` |
| M4 | Edge-collapse simplification | Quadric-error decimation behind the same `ops::simplify(Model&, const SimplifyOptions&)` contract, replacing clustering | a caller needs an exact triangle budget, or a real model's cluster result is judged insufficient at the requested ratio | `../design/meshstudio.md` 2.9, 9.2 |
| M5 | `save` and undo, and a tighter `canClose()` | Record the path the opener read on `ModelDocument`; `save` writes back there and clears dirty; snapshot a shallow model (shared meshes, O(#entries)) at the start of an Undoable command's body; flag `simplify` / `generate_normals` `CommandFlags::Undoable`; grow `models::cloneMesh()` for the one operation that must copy a mesh (`generate_normals --mode smooth`); `canClose()` refuses a dirty document once a source exists | a user asks for an edited document to stay in the file they opened (today `export` writes a new file and a dirty document closes freely) | `../design/meshstudio.md` 9.2, `N5`, `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 4 |
| M6 | A content plugin's build target is distinct from the product executable | `vn_add_plugin` gives the plugin a target name that does not alias the product executable's output, or documents the path target as the one spelling; consumers (`$<TARGET_FILE:...>`, `add_dependencies`) move with it in the same batch | a build script or developer names the plugin by its short name and gets the executable, or the full build is too slow to be the only safe way to build one plugin | `../design/apps-product-template.md` 2.10 / P4 |
