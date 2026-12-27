# ADR-2026-12-27: Direct face modification is a normal offset on one planar face

- Status: accepted
- Date: 2026-12-27
- Related: `../design/brep-source.md` 2.4 / 2.6 / 3.5 / 4.2 / 5 / 6 / 8, `../design/brepstudio.md` 2.3 / 2.6 / 2.8 / 3.7 / 4.2, `../design/brep-operations.md` 2.1 / 2.2, `../backlog/brepstudio.md` `BS8`, `src/base/brep/sdk/vine/brep/Edit.hpp`, `tests/test_brep/BrepSourceTest.cpp`, `tests/test_brepstudio/BrepStudioKitTest.cpp`

## Background

The source edit contract has one implementation, `brep::deleteFaces()`, and the design lists
`modify_face`/`replace_face` as planned on the same revision, element-map and atomic snapshot-install path.
Neither operation had a concrete input contract. "Replace face" needs a replacement surface or body and a way
for a user or caller to name it; no such input exists today, and inventing one before a consumer exists would
put an unused capability in the public SDK (`G8`).

At the same time `brep` and `BrepStudio` need a real direct modeling edit: a user selects a planar face of a
solid body and moves it along its normal by a signed distance. That operation is well-defined from the selected
face and one number, it changes topology and geometry without a parametric feature history, and it exercises the
same immutable revision, complete element map and paired projection pipeline as face deletion.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A A normal-offset edit on one planar face: `brep::offsetFace(body, face_id, distance)` adds material for a positive distance and removes it for a negative distance, then unifies coplanar split faces; `modify_face` exposes it as a declared `distance` parameter | Concrete, small input contract; same `EditResult`/`ElementMap`/`AssemblyEdit`/projection path; useful direct modeling operation; planar face and signed distance are checkable before work; no second edit protocol | One face at a time; non-planar faces refused; needs OpenCASCADE's `TKFeat` feature module and its boolean/healing dependencies |
| B Replace face by a supplied surface or donor face/body | Closer to a generic "replace face" tool | No way to name the replacement today (`G8`); geometric sewing/trimming and failure rules would have to be invented before there is a consumer |
| C Transform the whole body | Trivial to implement | Not a face edit, bypasses topology identity and has no face selection semantics |
| D Add a parametric feature history for move-face | Natural for a conventional CAD product | Out of scope (`brep-source.md` 1.3); source is direct B-rep snapshots, not feature evaluation |
| E Leave face modification pending | No new backend modules | No second edit operation exists to validate the shared edit/result/map pipeline in product commands |

## Decision

**Option A.**

- `brep::offsetFace(const Body&, ElementId face_id, double distance)` validates the face id and that the
  selected face is planar, computes the face's outward normal from its surface and orientation, moves the face by
  the signed distance (positive grows the solid, negative recesses it), unifies coplanar faces created by the
  backend operation, and returns the same `EditResult` with a new immutable `Body` revision and complete all-kind
  `ElementMap`. A zero distance is an accepted no-op (`ok == true`, `changed == false`); unknown/non-planar faces,
  non-finite values and backend refusals are refusals with no new body.
- The backend branch uses OpenCASCADE's feature prism (`BRepFeat_MakePrism`) and same-domain unification
  (`ShapeUpgrade_UnifySameDomain`). The CMake helper gains a `FACE_EDIT` option that links `TKFeat` and
  `TKShHealing` beside the boolean modules `TKFeat` depends on; those headers and libraries stay PRIVATE to
  `brep`.
- `brepstudio::Kit::offsetFaceInAssembly()` applies the operation to one stable `PartId`/`BodyId` body, commits
  one `AssemblyEdit` snapshot and projects it through the paired projection under the same caller-owned
  `TessellationCache`; `BrepDocument::offsetFace()` installs it through the same undo/transition pipeline as
  `deleteFaces()`. The product command is `modify_face` with one required `distance` number and a
  one-planar-face selection rule.
- `replace_face` / `replaceFaces` leaves the current contract and design tables. It returns only through the
  backlog (`BS8`) when a real replacement input exists; no placeholder API is kept.

## Consequences

- Good: the second source edit uses the one shape-to-topology builder, element map, assembly transaction and
  projection pairing, so the document/view/selection pipeline is proven against two operations rather than one
  (`G1`, `G3`, `G11`, `G13`).
- Good: the operation has a checkable, typed contract (`G4`): one planar face and a finite signed distance;
  failures are refusals and input snapshots are immutable.
- Bad / cost: `brep` links `TKFeat` / `TKShHealing` and, transitively, OpenCASCADE's boolean modules for a direct
  face edit. That is the concrete need the backend link paid for; it does not expose general boolean/sewing
  operations in the public API (`../backlog/brep.md` item 1 stays trigger-gated).
- Bad / cost: the feature operation can rebuild adjacent faces and edges; the element map truthfully reports
  created and deleted ids rather than preserving an ordinal. Offset is one planar face at a time and does not
  cover curved-face offsets, multi-face registration or arbitrary surface replacement.
- Trigger (when to reopen): a consumer can name a replacement surface/body or needs curved/multi-face
  modification; then design an explicit replacement request rather than widening `offsetFace` silently.

## Evidence

- Design: `../design/brep-source.md` 2.6 / 3.5 / 4.2 / 6 / 8; `../design/brepstudio.md` 2.3 / 2.6 / 3.7 / 8.
- Surface: `src/base/brep/sdk/vine/brep/Edit.hpp` (`offsetFace`), `src/base/brep/src/Edit.cpp`,
  `src/apps/brepstudio/kit/sdk/brepstudio/kit/Editing.hpp` (`offsetFaceInAssembly`),
  `src/apps/brepstudio/plugins/brepstudio/src/commands/ModifyFaceCommand.*`.
- Tests: `BrepSourceTest.OffsetFaceMovesAPlanarFaceAndReportsAnElementMap`,
  `BrepSourceTest.OffsetFaceRefusesUnknownNonPlanarAndInvalidRequests`,
  `BrepStudioKitTest.OffsetFaceInAssemblyReplacesOneBodyAndReusesUnchangedProjection`,
  `BrepStudioTest.DocumentModifyFaceUndoRedoAndCommandKeepStateCoherent`.
