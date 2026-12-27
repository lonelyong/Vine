# BrepStudio backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

The product design is `../design/brepstudio.md`; the editable source, assembly and projection design is
`../design/brep-source.md`; the decision is
`../decisions/ADR-2026-12-26-brep-source-is-a-separate-layer.md`. The implemented feature sets are indexed in those
two design pages; they are not listed here, because a plan with no trigger is not a backlog item.

## 1. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| BS2 | Shared product B-rep viewer assessment/extraction | Compare BrepStudio's assembly-aware view modules (`BrepScene`/`BrepElements`/`BrepSelection`/`BrepHighlight`/`BrepPickTool`, `OccurrencePath` + `PartId`/`BodyId`/`ElementId` addresses) with MeshStudio's ordinal-addressed modules; extract a shared product viewer or common address/index only if the two rules can genuinely converge without a second abstraction | BrepStudio's view now carries product-private display/selection/highlight code beside MeshStudio's, and a change must land in both or a third B-rep product-view consumer appears; a mechanical move is blocked by the different address models | `../design/brepstudio.md` 2.5, `../design/meshstudio.md` 2.22 |
| BS3 | Per-occurrence part-definition override | Add an explicit "make unique" operation that clones a shared `Part` definition for one occurrence path (new stable `PartId`/`BodyId`s, fresh element ids, undo entry) while leaving other occurrences and shared subassemblies untouched | a user needs to edit one placement of a shared part definition without changing all instances | `../design/brep-source.md` 2.6, `../design/brepstudio.md` 2.7 |
| BS4 | Boolean/body merge edits | Implement explicit solid fusion/body merge (and any sewing needed) as a `brep` source edit returning a new body plus element map; keep it separate from display and export flattening | a user asks to combine bodies/parts into one solid, or a B-rep operation needs boolean result topology | `../design/brep-source.md` 2.8, `../backlog/brep.md` item 1 |
| BS6 | XCAF colors/materials/visibility in the source/product | Carry optional XCAF part/face colors, material associations and visibility into the product projection without turning them into source topology identity | a user needs a STEP assembly to display its original part colors/materials/visibility after open | `../design/brep-source.md` 2.7, `../design/brepstudio.md` 2.3 |
| BS7 | 3D box selection and hover preselection | Add drag rectangle/window-crossing selection and hover preselection over the existing `SelectionDomain`/`SelectionMode` state: screen-rectangle candidate query over the display map, preselection state kept separate from committed selection, and no per-element draw/overlay storm | a user needs rectangular multi-selection or hover feedback before clicking, or an assembly selection workflow requests it | `../design/brepstudio.md` 2.4 |
| BS8 | Replace face by a named surface/body | Add explicit face replacement from a caller-supplied surface or donor body/face (selection or surface input, geometric trimming/sewing, immutable body revision + complete element map); keep it separate from the planar normal `offsetFace` edit | a user needs to replace a face with another supplied surface/body and the UI/API can name the replacement; today only one-planar-face normal offset exists | `../design/brep-source.md` 2.6, `../design/brepstudio.md` 2.6 |
