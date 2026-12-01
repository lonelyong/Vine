# Mesh Studio backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The product's current design is `../design/meshstudio.md`. The decisions behind its shape are
`../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md` (the library) and
`../decisions/ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` (structure, selection,
parameters, undo).

## 1. Actionable Now (No Trigger)

### M6 Structure panel and model-addressed selection

The picker exists and nothing reads it, and `model->nodes()` has no reader: the workbench cannot show what the
file is made of, and a picked part cannot be acted on. Shape decided by
`ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 1-2:

- `graphics::SceneBuild` returns the model-node to scene-node map it builds (one pointer per node); the view
  keeps it across a rebuild and re-resolves the selection through it.
- `ModelRenderView` keeps the selection as a MODEL node index: a click sets it, a rebuild re-resolves it, and a
  node that disappeared clears it - never a dangling scene pointer.
- A Structure dock (a `Control`, like `ModelInfoPanel`) lists the current document's node tree: name, per-part
  visibility (`Node::setVisible`), the selected row and that part's triangle count; it re-reads on `changed`.
- `frame_selection` is the first command that reads the selection: the view aims its camera at the selected
  node's world box (`Node::boundingBox`, the maths `fitToScreen()` uses) and refuses with `NotApplicable` when
  nothing is selected. The panel's visibility toggle is view state and costs no document change.
- Measurement rides on the same panel: bounding-box size in the source's own units (the loader never rescales,
  `N1`), plus the selected part's figures.

Acceptance: a case that picks a part, reads it through the panel and `frame_selection`, then rebuilds the
document (`commitChange()`) and requires the selection to survive; a case that toggles a part's visibility and
requires the scene to change while the document stays clean; a case that frames a known node and requires the
camera to sit in front of that node's box. Library-side cases in `test_meshstudio`, Qt-side in `test_gui`, by
what each actually exercises.

Known trap: `sceneFromModel` shares buffers per mesh, so the map is by NODE, not by geometry - a node that
draws two entries has two geometry leaves under one scene node, and the map must name the node the panel row
stands for.

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| M3 | A flow composed of child commands | `executeChild(name, args, target)` (availability judged against the target the parent hands over), then a `batch` command whose steps are `open_mesh` / `simplify` / `generate_normals` / `export` themselves, so a batch run gets each step's declaration, history entry, progress and cancellation point; `convert` becomes the degenerate case | a second composition is asked for, or a batch run has to report per-step progress/history (today `convert` composes the operation layer and reports one outcome) | `../design/meshstudio.md` 2.7, `ADR-2026-12-01-meshstudio-business-is-a-product-library.md` |
| M4 | Edge-collapse simplification | Quadric-error decimation behind the same `ops::simplify(Model&, const SimplifyOptions&)` contract, replacing clustering | a caller needs an exact triangle budget, or a real model's cluster result is judged insufficient at the requested ratio | `../design/meshstudio.md` 2.9, 9.2 |
| M5 | `save` and undo, and a tighter `canClose()` | Record the path the opener read on `ModelDocument`; `save` writes back there and clears dirty; snapshot a shallow model (shared meshes, O(#entries)) at the start of an Undoable command's body; flag `simplify` / `generate_normals` `CommandFlags::Undoable`; grow `models::cloneMesh()` for the one operation that must copy a mesh (`generate_normals --mode smooth`); `canClose()` refuses a dirty document once a source exists | a user asks for an edited document to stay in the file they opened (today `export` writes a new file and a dirty document closes freely) | `../design/meshstudio.md` 9.2, `N5`, `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 4 |
| M7 | The GUI parameter form | Build a command's parameters from `CommandParameterSet` (kind to widget, defaults, `choices`, range) and submit them as `CommandArguments`, so the GUI reaches the values the CLI already can; framework batch, the product states only defaults and bounds | a GUI user must run `simplify` at a ratio the ribbon cannot pass (today every GUI run uses the declared default 0.5) | `../design/meshstudio.md` 9.2, `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 3 |
