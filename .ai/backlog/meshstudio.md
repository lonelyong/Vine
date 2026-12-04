# Mesh Studio backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The product's current design is `../design/meshstudio.md`; the editing round is designed in
`../design/meshstudio-editing.md`. The decisions behind its shape are
`../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md` (the library),
`../decisions/ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` (structure, selection,
parameters, undo), and `../decisions/ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md`
(element addresses, replacement, merge by material).

## 1. Actionable Now (No Trigger)

Empty.

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| M3 | A flow composed of child commands | `executeChild(name, args, target)` (availability judged against the target the parent hands over), then a `batch` command whose steps are `open_mesh` / `simplify` / `generate_normals` / `export` themselves, so a batch run gets each step's declaration, history entry, progress and cancellation point; `convert` becomes the degenerate case | a second composition is asked for, or a batch run has to report per-step progress/history (today `convert` composes the operation layer and reports one outcome) | `../design/meshstudio.md` 2.7, `ADR-2026-12-01-meshstudio-business-is-a-product-library.md` |
| M4 | Edge-collapse simplification | Quadric-error decimation behind the same `ops::simplify(Model&, const SimplifyOptions&)` contract, replacing clustering | a caller needs an exact triangle budget, or a real model's cluster result is judged insufficient at the requested ratio | `../design/meshstudio.md` 2.9, 9.2 |
| M5 | `save` and undo, and a tighter `canClose()` | Record the path the opener read on `ModelDocument`; `save` writes back there and clears dirty; snapshot a shallow model (shared meshes, O(#entries)) at the start of an Undoable command's body; flag `simplify` / `generate_normals` / the editing commands `CommandFlags::Undoable`; grow `models::cloneMesh()` for the one operation that must copy a mesh (`generate_normals --mode smooth`); `canClose()` refuses a dirty document once a source exists | a user asks for an edited document to stay in the file they opened (today `export` writes a new file and a dirty document closes freely) | `../design/meshstudio.md` 9.2, `N5`, `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` 4 |
| M10 | Derived adjacency | A vertex-to-faces / edge-to-faces table built on demand and discarded when the mesh changes, for grow/shrink selection and for `M4`; never stored in `models::Mesh` and never produced by a loader | an editing tool needs neighbours, or `M4` starts | `../design/meshstudio-editing.md` 2.6, `N1` |
| M11 | Weld and compact vertices | Explicit operations that merge coincident vertices and drop unreferenced ones, with a reported count; the loader keeps not welding (its measured reason is recorded beside its flag list) | a source's per-corner soup makes an edit or a simplification visibly poor and the user asks for a cleanup | `../design/meshstudio-editing.md` 2.6, `../design/meshstudio.md` 2.6 |
| M12 | Import another document (append) | `ops::appendModel(model, source)` rebasing node and entry indices and attaching the source root, then reusing `merge` to flatten; a command that loads a file into the current document (MeshLab's layer import, not a new list) | a user asks to combine two opened files into one model | `../design/meshstudio-editing.md` 2.5 |
| M13 | Stable element ids across an edit | A per-entry element map that lets a triangle selection and an undo entry survive a face edit (today ordinals renumber and the view clears the selection) | a user asks for a selection to survive a delete, or undo restores a selection | `../design/meshstudio-editing.md` 2.1, `N1` |
| M15 | Visual move (a transform gizmo) | A press-claiming tool over gizmo handles: hover highlight, axis / plane constraint from the camera, a view-owned preview transform written to EVERY scene placement of the selected model node, and a commit that states the transform for a command (undo with `M5`). Needs what `SceneBuild::nodes` does not keep (every placement of a shared node, and a writable transform on an identity node), a screen-constant handle reach, and the gizmo content | a user asks to move or rotate a part in the viewport (today `merge` bakes transforms and nothing edits one) | `../design/graphics-interaction.md` 9.4 / P9 / P10, `../backlog/graphics.md` `T93` |
| M16 | Visual cut (section and plane split) | Two capabilities, one handle, and the difference is named: (a) a SECTION VIEW is a clip plane plus an optional cap in the render path (graphics `T88`), view-only, never dirties the document; (b) a PLANE CUT is an edit that splits the geometry (a boolean through `../backlog/brep.md`, or a mesh plane split) and commits through an asynchronous command with progress. The interaction is the same drag-a-plane tool | (a) a user needs to look inside a model; (b) a user needs to split a part into two, and the geometry operation exists | `../design/graphics-interaction.md` 9.4 / P11, `../backlog/brep.md`, `../backlog/graphics.md` `T88`, `M5` |
