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
| M7 | The GUI parameter form | Build a command's parameters from `CommandParameterSet` (kind to widget, defaults, `choices`, range) and submit them as `CommandArguments`, so the GUI reaches the values the CLI already can; framework batch, the product states only defaults and bounds | a GUI user must run `simplify` at a ratio the ribbon cannot pass (today every GUI run uses the declared default 0.5) | `../design/meshstudio.md` 9.2, `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 3 |
