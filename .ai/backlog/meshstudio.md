# Mesh Studio backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The product's current design is `../design/meshstudio.md`; the decision behind its shape is
`../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md`.

## Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| M3 | A flow composed of child commands | `executeChild(name, args, target)` (availability judged against the target the parent hands over), then a `batch` command whose steps are `open_mesh` / `simplify` / `generate_normals` / `export` themselves, so a batch run gets each step's declaration, history entry, progress and cancellation point; `convert` becomes the degenerate case | a second composition is asked for, or a batch run has to report per-step progress/history (today `convert` composes the operation layer and reports one outcome) | `../design/meshstudio.md` 2.7, `ADR-2026-12-01-meshstudio-business-is-a-product-library.md` |
| M4 | Edge-collapse simplification | Quadric-error decimation behind the same `ops::simplify(Model&, const SimplifyOptions&)` contract, replacing clustering | a caller needs an exact triangle budget, or a real model's cluster result is judged insufficient at the requested ratio | `../design/meshstudio.md` 2.9, 9.2 |
| M5 | `save` and undo, and a tighter `canClose()` | Write back to the document's source, snapshot before an Undoable command, and refuse closing a dirty document once there is somewhere for it to go | a write-back source is designed (today `export` writes a new file and a dirty document closes freely) | `../design/meshstudio.md` 9.2, `N5` |
