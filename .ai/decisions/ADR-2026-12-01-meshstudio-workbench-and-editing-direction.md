# ADR-2026-12-01: Mesh Studio's next round is a workbench - structure, selection, parameters, undo

- Status: accepted
- Date: 2026-12-01
- Related: `../design/meshstudio.md` (2.2, 2.3, 2.10, 9.2), `../backlog/meshstudio.md` (M5-M7),
  `../design/appfw-command-arguments.md`, `../design/appfw-command-manager.md` (F5, the snapshot hook),
  `ADR-2026-12-01-meshstudio-business-is-a-product-library.md`

## Background

The business now has one home and one image (`vn::MeshStudioCore`), so the remaining gap is not inside the
operations - it is the **session** around them. A mesh tool is read as a workbench: a viewport, a list of what
the file is made of, the current selection, a way to say what an operation should do, and a way to keep the
result. The product has the viewport and the operations; the other four are half-present.

What the tree already holds, and what nothing reads:

- `models::Model` carries a node tree (names, transforms, per-node mesh entries) and materials.
  `ModelInfoPanel` shows five aggregate rows (type, title, vertices, triangles, parts); `model->nodes()` has
  no reader anywhere in the product.
- `ModelRenderView` picks a part on click and highlights it by swapping in a highlight material
  (`ModelPickManipulator`), and `commitChange()` clears that selection and rebuilds the scene. No command, panel
  or button reads the selection, and the highlight is a pointer into a scene graph that the next rebuild throws
  away.
- `CommandParameterSet` already drives four readers (dispatch and validation, `commandUsageText`, the console's
  `promptParameter`, `CommandCompleter`). The ribbon binds `simplify` by name and passes no value, so a GUI run
  always uses the declared default `0.5`; only the CLI reaches `--ratio`.
- `CommandFlags::Undoable` and `CommandManager::setSnapshotHandler()` exist, and the manager's own contract says
  "Undo/Redo themselves are owned by the document layer, not by the CommandManager". Nothing installs a
  handler, no command is flagged Undoable, `ModelDocument` records no source path, and `canClose()` always
  answers true.
- `graphics::sceneFromModel()` converts the model's node tree into scene nodes (names travel, materials are
  shared) but returns only a root and counts - no model-node to scene-node map, so no component can say which
  scene node is part 3.
- `graphics::Node::setVisible()` exists: per-part visibility needs only the same map.

External practice, read as architecture rather than as features:

- **MeshLab** - `vcglib` kernel plus filter plugins that declare a name, a parameter list and the filter
  itself; the GUI's filter dialog, the layer list (per-mesh visibility) and `meshlabserver`'s batch all read
  those declarations. One declaration, several readers.
- **Blender** - operators carry `poll()` (availability) and typed properties and are invoked identically from
  menus, search and Python; the selection is addressable data that an operator acts on; undo is a session
  stack; save writes the whole file and a dirty close prompts.
- **FreeCAD** - the `App`/`Gui` split (the shape this product took in the previous ADR) with document
  transactions: undo belongs to the document that is restored.
- **ParaView** - the properties panel is generated from each filter's property descriptors, and `pvbatch` runs
  the same filters.

The convergent rules: the workbench reads the model's own structure instead of keeping a second copy; the
selection must be something an operation can act on, addressed in model terms; parameters come from the
declaration; undo belongs to whatever owns the content.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. A layer dialog listing the open documents (MeshLab's layer list) | One list of everything loaded | Duplicates the tab strip the shell already owns; the model's own node tree would still have no reader (`G1`) |
| B. **A Structure panel over the current document's node tree** | Reads data the model already owns; tabs stay the open set; the panel is the place per-part visibility and selection readouts live | Needs the model-node to scene-node map (see C/D) |
| C. Selection as flags on `Model` (Blender keeps element selection in mesh data) | A command reads it without touching the view | A click dirties the document; every loader and operation must ignore the flags; the model stops being what the file said (`G1`, `G10`) |
| D. **Selection as view state addressed by model indices** | Survives a rebuild; the document stays content-only; the framework keeps no selection taxonomy (`CommandTarget` already says abilities are interfaces) | The view must keep the index to scene-node map; a command must ask the view |
| E. A dialog per command | Full control over every field | A second declaration (names, types, ranges) that drifts from `CommandParameterSet` (`G1`) |
| F. **A form generated from `CommandParameterSet`** | The declaration gets a fourth reader; the GUI reaches the CLI's values | A framework batch: kind to widget mapping and a "ask for parameters" path |
| G. Undo as a framework stack | Every product gets it | Duplicates the document lifecycle; the framework's stated split leaves undo to the document type (`G2`, `G8`) |
| H. **Undo per document, snapshots are shallow models** | O(#entries) per step instead of O(vertices); the document is what an undo restores | Operations must not mutate a mesh a snapshot may share; `models` needs one clone helper |
| I. An inverse operation per command | No snapshot memory | Two implementations of every edit, and the pair drifts (`G1`) |
| J. A scripting host or a filter graph | Blender-style batch and pipelines | `D6`/`M3`: no second grammar, no consumer today (`G8`) |

## Decision

1. **The workbench reads the model's own structure.** The open set stays the tab strip; a Structure dock lists
   the CURRENT document's node tree (name, per-part visibility, the selected row) and re-reads on `changed`.
   No second list of documents and no parallel copy of the tree.
2. **Selection is view state addressed by model indices.** `ModelRenderView` keeps the selected node index and
   the model-node to scene-node map it builds during a rebuild; a command obtains it as an ability
   (`gui::targetView(target)` then `dynamic_cast<ModelRenderView*>`) and refuses with `NotApplicable` when the
   view is not one. `graphics::SceneBuild` grows that map - one capability with two consumers (selection and the
   panel's visibility toggle). The framework gains no selection type.
3. **The GUI asks for parameters through a form built from `CommandParameterSet`.** No per-command dialog: the
   declaration already states name, kind, default, choices and range. Framework batch (a kind to widget
   mapping plus a "prompt for the declared parameters" path for GUI hosts); the product only states defaults
   and bounds, and its command bodies read `CommandArguments` exactly as they do from the CLI.
4. **Undo belongs to the document, and a snapshot is a shallow model.** `ModelDocument` keeps a bounded stack
   of models built from the same nodes, entries and root (meshes and materials shared), so a step costs
   O(#entries). An Undoable command snapshots its TARGET at the start of its body
   (`ModelDocument::beginUndoableChange()`), because that is where the target is known; the manager's
   target-less `setSnapshotHandler()` is not installed by a tabbed host (see the trigger below). The rule that
   makes the sharing safe: **an Undoable command replaces entries, it never mutates a mesh in place** - today
   `generate_normals --mode smooth` mutates each mesh's normal channel, so it must produce a copy, and `models`
   grows one `cloneMesh()` for it. `ModelDocument` records the path its opener read; `save` writes back there
   and clears dirty; `canClose()` refuses a dirty document once that path exists. `simplify` and
   `generate_normals` declare `CommandFlags::Undoable`.
5. **Batch stays the CLI.** No scripting host and no filter graph (`D6`); a second composition is `M3` and
   waits for its trigger.

## Consequences

- Good: every panel and command reads one fact from its owner - the tree from `Model`, the selection from the
  view, the parameters from the declaration, the undo stack from the document. A new operation is still one
  function plus one command class, and it now reaches the GUI's parameter form for free.
- Good: the three "half features" become one workbench: the picker finally has a consumer, `nodes()` has a
  reader, and a click or a hide action is undoable in the same stack as a simplify.
- Bad / cost: `SceneBuild` gains a mapping and every conversion carries one more vector (one pointer per node);
  the view must rebuild that map on `changed` and keep the selection valid across it (a node that disappeared
  clears the selection rather than pointing into a scene node that no longer exists).
- Bad / cost: the shallow-snapshot rule is a discipline no type can enforce - an operation that mutates a mesh
  in place makes an older snapshot wrong. It is stated in the operation layer's header comment and pinned by a
  test: simplify, then undo, then compare the restored counts and a vertex with the source.
- Bad / cost: the parameter form is a framework batch before the product benefits; until it lands the GUI keeps
  running defaults (`M7`).
- Bad / cost: the manager's snapshot hook stays unused. It carries no target, so a tabbed host cannot answer
  "which document" from it without snapshotting every open document.
- Trigger (when to reopen): a second product needs snapshot-before-run across documents (then the hook grows the
  context it is missing), a second product needs parameters from a declaration (then the form moves out of
  appfw into the shared layer it belongs to), or an operation needs element-level editing (then selection moves
  from node indices to element ids, which is a `Model`-side vocabulary and a new ADR).

## Evidence

- `src/apps/meshstudio/plugins/meshstudio/src/ModelInfoPanel.hpp` - five aggregate rows; no reader of
  `nodes()` or `materials()`.
- `src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp` - `ModelPickManipulator`, `clearSelection()`
  called from the rebuild, highlight by material swap; no consumer outside the view.
- `src/apps/meshstudio/core/include/vine/meshstudio/ModelDocument.hpp` - `commitChange()`, `replaceModel()`,
  `isDirty()`; no source path, `canClose()` returns true.
- `src/fw/appfw/sdk/vine/appfw/Command.hpp` - `CommandFlags::Undoable` ("participates in Undo/Redo"),
  `CommandParameterKind` (String / Integer / Double / Point3d / File / Directory / Choice / OutputFile),
  `CommandTarget` (abilities are interfaces, the framework keeps no taxonomy).
- `src/fw/appfw/sdk/vine/appfw/CommandManager.hpp` - `setSnapshotHandler()` and its contract ("Undo/Redo
  themselves are owned by the document layer"); `promptParameter` is the console reader.

## Update (2026-12-01)

Decision 3 landed the same day as the framework batch it named: `gui::CommandParameterDialog` builds the form from
`CommandParameterSet` and `gui::executeCommandFromUi()` is the entry every command item now uses, so the ribbon
reaches the declared values instead of the defaults (`../design/appfw-command-arguments.md` F16,
`../design/meshstudio.md` §2.14). The consequence below that read "until it lands the GUI keeps running defaults
(`M7`)" is closed; the other decisions stand unchanged.
- `src/viz/graphics/sdk/vine/graphics/SceneBuild.hpp` - `sceneFromModel()` returns a root and counts only;
  `Node::setVisible()` exists.
- `src/apps/meshstudio/plugins/meshstudio/src/commands/SimplifyCommand.hpp` - `CommandFlags::None` today; the
  parameter set is declared once and read by the CLI.
- External: MeshLab's filter plugins + `meshlabserver`; Blender's operators + `poll()` + undo; FreeCAD's
  document transactions; ParaView's generated properties panel + `pvbatch`.
