# MeshStudio review 3: the algorithms, their contracts, and the numbers they actually produce

> **Status**: draft, non-authoritative - a working record. §2 is what the tree states, §3 is the findings, §4 is how the
> numbers were produced, §5 records what is a stated limit rather than a defect, §6 the proposed order, §7 verification
> commands. This round changed no file outside this page and its index entry; every finding is a decision left to the
> owner.
> **Last verified**: 2026-12-14, tree `fcfdc9ca` on `dev`. No source file was modified.
> **Scope**: the five algorithms of `meshstudio::Kit` and their support maths - `simplify()` (vertex clustering with a
> resolution search), `generateNormals()` / `smoothNormals()` (area-weighted normals, flat soup), `deleteTriangles()`
> (index rebuild + entry prune), `mergeNodes()` (transform baking, material grouping, DAG handling) and `modelBounds()`
> (world-space extent), plus `RunOperations` and `convert`'s chain. The contracts are read against `Operations.hpp`
> and `meshstudio.md` §2.9/§2.10; the oracle is `tests/test_meshstudio/MeshOperationsTest.cpp` (46 cases) and the
> editing/bounds/context cases in the same file. The GPU path, the commands and the front ends are out of scope (reviews
> 1 and 2).
> **Sources**: `kit/src/{Simplify,Normals,DeleteTriangles,Merge,Convert,RunOperations,ModelBounds}.cpp`,
> `kit/src/OperationDetail.hpp`, `kit/sdk/meshstudio/kit/Operations.hpp`, `src/base/models/sdk/vine/models/{Mesh,
> TriangleMesh,QuadMesh,MixedMesh}.hpp`, `tests/test_meshstudio/MeshOperationsTest.cpp`.
> **Backlog**: `../backlog/meshstudio.md` - this round would add one item (M-new, §6), not added here.
> **Numbering**: `U#` is this page's own set (review 1 `S#`, review 2 `T#`; design pages' `F#`/`N#`/`D#`/`T#` and
> backlog `M#` keep their own meaning).
> **Rule of evidence**: every numeric claim below is either a `file:line` or the output of a script in §4 that replays
> the source arithmetic verbatim. No peer claim about another library's algorithm is made in this round; the
> clustering-vs-collapse choice is the product's own rejected option (`D7`), not a peer statement.

## 1. Why this round is needed

Reviews 1 and 2 judged the product's concepts and its structure. The algorithms underneath them were read for their
contracts but never asked the algorithm question: **do they compute what their docstrings claim on the full input
domain, and do the tests observe the cases where they do not?** The mesh algorithms are the part of MeshStudio most
likely to be reused outside the product (that is the whole point of the kit as an SDK, `ADR-2026-12-04`), so a wrong
answer here travels further than a wrong button.

This is also the first round where a defect can be demonstrated by replaying the source arithmetic rather than by
reading alone. The conclusion first: **the algorithms are careful where they were tested and fragile exactly at the
untested edges.** One real defect is confirmed by replay - the simplification resolution search collapses a large
model to the coarsest grid for a wide, realistic target band (U1). Three further findings are contract gaps the suite
does not pin: normal generation reports a change on a model whose bytes it did not alter (U2), flat normals silently
drops every channel whose length disagrees with positions and never reports it (U3), and the merge's shared-node
refusal is checked on the *first-parent* tree while the bake walks every placement (U4). The rest of the algorithm
surface is honest about its limits and the tests encode those limits well.

## 2. What the tree states today

- **Simplification** (`Simplify.cpp`) clusters each mesh's vertices into an axis-aligned grid spanning the mesh box,
  averages positions per cell, drops collapsed and duplicate triangles, and searches for the resolution whose
  triangle count lands closest to `ratio * triangleCount()`. The search measures three candidates -
  `ceil(sqrt(target)) - 1, ceil(sqrt(target)), ceil(sqrt(target)) + 1` - clamped to `[2, 4096]`, is deterministic,
  and stages all entries so cancellation writes nothing (`Operations.hpp:246-271`).
- **Normals** (`Normals.cpp`) are area-weighted: `smoothNormals()` sums each triangle's cross product into its three
  corners and normalises (`OperationDetail.hpp:60-86`); flat mode rebuilds a corner soup with one face normal per
  vertex. A model with no face refuses; a cancelled smooth run keeps the meshes already authored.
- **Deletion** (`DeleteTriangles.cpp`) groups refs by entry, rebuilds each entry's index stream over adopted vertex
  channels, prunes entries whose last triangle went, and remaps every node's `meshes` list. Out-of-range ordinals are
  ignored; an entry whose triangle count equals the valid removal count is pruned wholesale.
- **Merge** (`Merge.cpp`) takes the effective roots (dropping roots nested in another selected root), refuses a
  selection sharing a node with an unselected parent, bakes each placement by the transform relative to the nearest
  common ancestor's surviving parent, groups triangles by `Material` identity, and reindexes nodes and entries.
- **Bounds** (`ModelBounds.cpp`) walks the node tree with an accumulated transform, boxes each entry's positions,
  transforms that box, and unions the results; cycles are cut at the second visit.
- **Tests** (`MeshOperationsTest.cpp`) pin: plane normals along +Y with unchanged counts, flat normals as a soup, a
  refusing model without faces, simplification reducing count and staying in the box, determinism, normal-channel
  re-authoring after a simplify, ratio bounds, quad deletion normalising to triangles, merge baking transforms and
  grouping by material, bounds applying transforms and surviving a cycle, and cancellation/monotonic progress.

## 3. Findings

### U1 (high): the resolution search's skip branch silently returns the coarsest grid for a wide target band

**The defect.** `chooseResolution()` initialises `best_resolution = kMinClusterResolution` (2) and only replaces it
inside the loop when a candidate is measured (`Simplify.cpp:227-244`). Every candidate above `kMaxClusterResolution`
(4096) is `continue`d without a measurement (`:231-233`). If *all three* candidates exceed 4096, the loop measures
nothing and returns 2 - the coarsest grid. The caller then clusters at `resolution = 2`, which is 2³ cells and yields
at most a handful of triangles, and reports `changed = true` because the triangle count fell
(`Simplify.cpp:420-430`). A user asking to keep 90 % of a large mesh gets a model with roughly eight triangles and no
error.

**The trigger is not exotic.** `estimate = ceil(sqrt(target))`; the lower candidate is `estimate - 1`. All three are
skipped when `estimate - 1 > 4096`, i.e. `target > 4097² = 16,785,409`. The target is `round(ratio * triangleCount)`
(`Simplify.cpp:369`, `:392`), so a mesh of ~18 M triangles at `ratio = 0.95` (target 17.1 M) or 20 M at `0.9` (target
18 M) lands squarely in the band. These are ordinary sizes for a scanned or CAD-derived mesh. Script replay (§4)
confirms the exact boundary and three concrete inputs; the tests' largest fixture is 128 triangles.

**Why nothing catches it.** The three-candidate list is justified by "a surface covers about `resolution²` cells and
each cell about two triangles" (`:222-223`), which is only an estimate for an *open surface*. At the ceiling the
estimate overshoots the clamp and the code has no fallback - neither "use 4096, the finest grid the cap allows" nor
"the cap cannot reach this target, report `changed == false`". The invariant the docstring promises - "the resolution
whose triangle count lands closest to `ratio * triangleCount`" (`Operations.hpp:64-66`) - is false in this band.

**Options, for the owner.**
1. Clamp the estimate into the legal window: `estimate = min(estimate, kMaxClusterResolution - 1)`, then build the
   candidates from that. The search then returns 4096 - the closest it can get - and the "target not promise"
   contract (N6/P6) absorbs the shortfall honestly.
2. If a target above the grid's ceiling is a refusal in this algorithm, detect it before the loop and return
   `ok == true, changed == false` with a message naming the ceiling; a caller then knows nothing was simplified.
3. Raise `kMaxClusterResolution` to cover the band. This changes memory use and is a band-aid: any fixed cap has a
   band above it, so (1) or (2) is still needed.

Option 1 is one line and preserves the stated contract; it is the recommended fix.

### U2 (medium): `generateNormals` reports `changed` on a model whose bytes it did not change

`OperationResult::changed` means "the model is different" and a no-op must answer `ok` with `changed == false`
(`Operation.hpp:23-25`, `meshstudio.md` §2.5). `simplify` honours this: it counts `reduced` and returns
`changed == false` with "no mesh could be reduced at this ratio" when nothing moved (`Simplify.cpp:442-447`).
`generateNormals` does not. It counts `authored` - the number of meshes it *visited* - and returns `changed` defaulting
to `true` after any mesh with faces (`Normals.cpp:136-176`). Running smooth normals twice on the same model writes the
same area-weighted values the second time, marks the document dirty, triggers one `changed` broadcast, and rebuilds
the view's scene (review 1 S4's dirty flag, now with no content behind it). The suite's
`SmoothNormalsPointOutOfThePlaneWithoutMovingTheCounts` asserts `changed == true` on the *first* run, so it pins the
wrong side of the contract and has no second-run case.

The distinction matters for scripts and for the GUI: a command that claims a change is a command a caller may record,
present as an undo step, or use as a gate. A no-op that says "changed" is indistinguishable from a real edit at the
command boundary. Note the same function already has the two-valued notion it needs - `authored` tells it how many
meshes it touched, but not whether any normal differed. Comparing the new array against the old one before
`setNormals()` is the natural implementation; if that comparison is judged too expensive for a large mesh, the
docstring should state that smooth mode always reports a change, and §2.5's no-op rule should be scoped to
`simplify` alone rather than claimed for every operation.

### U3 (low-medium): flat normals drop every channel whose length disagrees with positions, silently

`flatNormalMesh()` carries texcoords and colours only when `size() == positions().size()` (`Normals.cpp:31-36`,
`:62-67`), and the docstring says such a channel "is dropped, exactly as the consumers would drop it" (`:23-24`). That
is a reasonable local rule, but the operation reports success and a change regardless: a source with a per-corner UV
layout (a wedge-mapped mesh, or any mesh whose UV channel was authored per face corner rather than per vertex) comes
out of `generate_normals --mode flat` with **no UVs at all**, and the result is `ok == true, changed == true`. A model
the user expected to keep its texture is silently untextured; the info panel's counts do not reveal it because the
vertex count triples by design (N/P7). The suite's flat test builds a plane with no texture channels, so the drop is
never exercised.

This is not a crash and the drop is documented at the helper, but the documented *operation* answer
(`Operations.hpp:288-301`) never mentions that a channel may be lost. Either report the drop in `OperationResult::message`
while keeping `ok == true` (the write succeeded, but the caller learns what it cost), or state the channel rule in the
public docstring so a GUI that offers flat normals can warn. `simplify` already faces the same question and answers it
in N6 ("texture coordinates are its representative corner's"); flat mode should be equally explicit.

### U4 (low): merge's shared-node refusal is evaluated on the first-parent tree, but the bake walks every placement

`mergeNodes()` refuses a selected node that has an unselected parent (`Merge.cpp:249-275`) using a `parents[]` table
built from **all** parent edges (`:236-244`). The world transforms, however, are computed on a first-parent tree:
`walk_world()` visits each child only once (`!seen[child]`, `:282-294`), and the bake's `walk_geometry()` re-walks from
each effective root with its own `on_path` guard (`:365-393`), so a node drawn by two parents contributes two
placements - as the docstring intends (`Operations.hpp:389-390`).

The subtle case is a selected node whose *first* parent is inside the selection but whose *other* parent is outside
it. The refusal check sees an outside parent and refuses, which is conservative and safe. The opposite case - an
unselected node whose outside parent is not its first parent - is handled by the same table. So the check is stricter
than the bake, not looser: no silent data loss. It is recorded as a low finding because the two structures (all-parents
table vs first-parent world walk) answer "where is this node drawn" differently, and a future change to either one
could turn the conservative refusal into a real one. The invariant deserves a comment beside `walk_world` stating
that its first-parent world is only used for *this node's* bake and the safety check uses the full parent table; today
the reader is left to infer it.

## 4. How the numbers were produced

All replay scripts ran outside the repository; none modified the tree. The outputs below are from Python transcripts on
2026-12-14.

**(a) U1 boundary.** Replaying `chooseResolution()` exactly (`estimate = ceil(sqrt(target))`,
`lower = estimate > 3 ? estimate - 1 : 2`, skip any candidate `> 4096`, initial `best = 2`):

```
target must be < triangle_count AND estimate-1 > 4096  =>  target > 4097^2 = 16785409
triangles=1000000   ratio=0.5  target=500000    candidates [707, 708, 709] -> normal search
triangles=20000000  ratio=0.9  target=18000000  ALL CANDIDATES SKIPPED -> best_resolution=2
triangles=20000000  ratio=0.8  target=16000000  candidates [3999, 4000, 4001] -> normal search
triangles=18000000  ratio=0.95 target=17100000  ALL CANDIDATES SKIPPED -> best_resolution=2
triangles=100000000 ratio=0.2  target=20000000  ALL CANDIDATES SKIPPED -> best_resolution=2
```

Note the 20 M / 0.8 case: its target is just below the boundary and searches normally, so the defect is a narrow band
in *target*, not in model size alone - exactly the shape a boundary test should pin.

**(b) Cell-key capacity (checked clean).** `(x·res + y)·res + z` at `res = 4096` peaks at `68,719,476,735`, well
inside `uint64_t`; no overflow at the current cap. This matters because option 3 of U1 (raising the cap) is bounded by
this arithmetic, not by the hash.

**(c) Resolution/triangle scale (context for the estimate).** The code's own model - a surface covers ~`res²` cells,
~2 triangles per cell - gives `res=2 → ~8`, `res=32 → ~2048`, `res=128 → ~32768` triangles. This is why
`ceil(sqrt(target))` is a good *open-surface* estimate and why it overshoots the cap for a large target; it is not a
defect in itself (the algorithm says the ratio is a target).

**(d) Triangulation consistency (checked clean).** `Mesh::triangleCount()`/`triangleCorners()` are virtual
(`Mesh.hpp:370`, `:389`); QuadMesh splits each quad `(c0,c1,c2)`/`(c0,c2,c3)` (`QuadMesh.hpp:70-89`), MixedMesh fans
each face (`MixedMesh.hpp:148-174`), both documented as the same rule `toTriangleMesh()` uses. So
`ModelDocument::meshTriangleCount()` (which converts quad/mixed to a triangle mesh) and the kit algorithms (which
read the virtuals) count the same triangles; the panel's numbers agree with what simplify/delete operate on. The
tests pin the quad-delete path (`MeshOperationsEditTest.DeletingFromAQuadMeshNormalizesItToTriangles`).

## 5. Stated limits that are not findings

Recorded so the next reviewer does not re-report them as defects:

- **Ratio is a target, not a count** (`Operations.hpp:64-66`, N6, P6): the grid can only hit counts its cells allow;
  a coarse ratio keeps its representative vertex's UVs; re-parameterisation is out of scope.
- **Vertex clustering cannot introduce non-manifoldness or a new self-intersection** (`Operations.hpp:254-256`); the
  alternative (edge collapse) is rejected in `D7` and gated by backlog M4. This round did not re-litigate that choice.
- **Cancellation sparing already-authored meshes** in `generateNormals` (`Operations.hpp:294-296`) is documented and
  internally consistent (each authored mesh is valid); review 1 S7 records that it contradicts the *base class*
  sentence, which is the place to settle it.
- **Delete keeps unreferenced vertices** (`Operations.hpp:336-338`): the vertex count does not fall, by design; the
  entry is pruned only when its last triangle goes.
- **`export` reports no progress** and `convert` uses a fixed simplify-then-normals order: both are recorded in §9.2
  and backed by D6/N9; review 1 S3 and review 2 cover the command side.
- **`unitNormal()` returns +Z for a directionless sum** (`OperationDetail.hpp:73-85`): a stated convention for unused
  vertices and degenerate faces, not a silent zero.

## 6. Proposed order

1. **U1** - one-line clamp of the estimate to `kMaxClusterResolution - 1`, plus a test with a target above
   `kMaxClusterResolution²` using a cheap synthetic mesh whose virtual `triangleCount()`/target can be driven without
   materialising 18 M triangles (a test seam in `chooseResolution`, or a subdivided plane at a size that crosses the
   boundary). This is the only finding with a user-visible wrong answer at a realistic input size.
2. **U2** - decide what `changed` means for normals. Comparing old/new arrays is the faithful fix; scoping the
   docstring to "simplify reports no-op" is the cheap one. Update the first-run test to keep its assertion and add a
   second-run case for whichever contract is chosen.
3. **U3** - add the channel-drop fact to `Operations.hpp`'s flat-mode docstring and to `OperationResult::message`,
   with a one-case test that gives a flat-normal source a mismatched UV array and asserts the message.
4. **U4** - a comment beside `walk_world()` naming the two parent facts; no behaviour change.
5. If turned into a backlog entry: one `M#` for U1 (resolution cap boundary) is warranted; U2-U4 are small
   contract/test edits that fit the existing `meshstudio.md` §2.9/§2.10 pages.

## 7. Verification commands

All read-only; run from the repository root.

```bash
git rev-parse --short HEAD                                          # fcfdc9ca at time of writing
sed -n '220,246p' src/apps/meshstudio/kit/src/Simplify.cpp           # U1: skip branch, initial best=2
python3 -c 'import math; print(4097**2)'                             # U1: 16785409
grep -n "authored\|result.changed\|result.ok = true" \
  src/apps/meshstudio/kit/src/Normals.cpp                            # U2
grep -n "carry_texcoords\|carry_colors" \
  src/apps/meshstudio/kit/src/Normals.cpp                            # U3
grep -n "seen\[child\]\|parents\[child\]\|on_path\[index\]" \
  src/apps/meshstudio/kit/src/Merge.cpp                              # U4
grep -rhoE 'TEST(_F)?\([A-Za-z]+, [A-Za-z0-9_]+\)' \
  tests/test_meshstudio/*.cpp | wc -l                                # 46 cases, none at the U1 boundary
python3 scripts/check_ai_docs.py --strict                            # index and live-page references
```
