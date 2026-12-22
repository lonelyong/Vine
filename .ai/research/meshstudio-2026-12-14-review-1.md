# MeshStudio review 1: the framework, the concepts, and what a mesh studio borrows from its peers

> **Status**: draft, non-authoritative - a working record. §2 is what the tree states, §3 is the findings, §4 is how the
> peer material was checked, §5 is what does NOT transfer, §6 proposes an order, §7 lists the verification commands.
> This round changed no file outside this page and its index entry; every finding is a decision left to the owner.
> **Last verified**: 2026-12-14, tree `fcfdc9ca` on `dev`. No source file was modified.
> **Scope**: the framework and concept layer of `meshstudio` - the three-way split (`kit` / content plugin / two front
> ends), the operation abstraction, the progress/cancellation seam, the document model, selection identity and the
> edit/undo story - read against `.ai/design/meshstudio.md`, `meshstudio-editing.md`, `meshstudio-reload.md`,
> `apps-product-template.md` and the product's ADRs. The algorithms themselves (`Simplify.cpp`, `Merge.cpp`,
> `Normals.cpp`, `DeleteTriangles.cpp`) were read for their CONTRACTS, not audited numerically; the graphics, appfw and
> async modules are out of scope (their own review series cover them). This is the product's first review; its
> findings are concept and architecture questions, not the low-level defect hunt of the graphics series.
> **Sources**: `src/apps/meshstudio/kit/**`, `src/apps/meshstudio/plugins/meshstudio/src/**`,
> `src/apps/meshstudio/{gui,cli}/main.cpp`, `src/viz/graphics/src/SceneBuild.cpp`, the three design pages above,
> `.ai/memory/meshstudio.md`, `.ai/backlog/meshstudio.md`,
> `.ai/decisions/ADR-2026-11-02-english-source-language.md` and the twelve 2026-12-01..14 product ADRs.
> **Backlog**: `../backlog/meshstudio.md` - this round adds no entry; §6 lists what it would add, for approval.
> **Numbering**: `S#` is this page's own set. The design pages' `F#` / `C#` / `R#` / `N#` / `D#` / `T#` / `P#` and the
> backlog's `M#` keep their own meaning.
> **Rule of evidence**: every finding names a `file:line` or a design sentence quoted beside it; no peer claim is
> stated without the source check recorded in §4.

## 1. Why this round is needed

MeshStudio is the repository's reference product: `apps-product-template.md` names it as the implementation every
future product is measured against, and its three design pages are unusually complete - they state the goals, the
rejected options and the known gaps with a discipline most modules do not have. That is exactly why it has never been
reviewed as a whole. The graphics and appfw series checked the machinery underneath it; nobody has asked the product
question: **do the concepts the product advertises actually reach the paths a user runs, and are the abstractions it
builds shared by more than one consumer?** The peer set matters here because the design pages invoke MeshLab, Blender
and VTK as the models being followed (`meshstudio.md` §1.1, `meshstudio-editing.md` §1.1); this round checks that
comparison against the current state of those projects rather than against a 2024 memory of them.

The conclusion first: **the layering is sound and one progress vocabulary really is shared end to end, but three
advertised concepts are hollow in the shipped paths** - `implemented` has no producer, `Operation` has no consumer
outside a one-shot batch call, and `convert`'s three-band progress never reaches a host. Two structural decisions
(selection as view state, no stable element identity) make the product's "three front ends run the same operations"
claim false for all three edit commands, as a direct and foreseeable consequence. None of these is a crash; all of
them are things a reviewer should settle before the product is copied as the template.

## 2. What the tree states today

- **One product, three front ends, one kit.** `meshstudio.md` §2.1 and `ADR-2026-12-01-meshstudio-business-is-a-product-library.md`
  put the algorithms in `meshstudio::Kit` (no Appfw, no Graphics), the commands and `ModelDocument` in the product
  plugin, and make `gui/main.cpp` (33 lines) and `cli/main.cpp` (23 lines) declarations over the shared app-support
  unit. The conclusion of §1.4 is "all three front ends ... run the same operations".
- **An operation is a configured object.** §2.15 and `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md`
  make `kit::Operation` the product SDK: "a consumer that is C++ rather than a command line configures a step once and
  applies it to several models"; F14, T21-T23 pin it with tests. `runOperations()` is the composable seam and
  `convert` is its batch consumer (§2.7).
- **Three operation outcomes.** §2.5 and P3 give `OperationResult` three independent facts; `implemented == false`
  is mapped by `commitModelEdit()` (`commands/ModelCommandSupport.hpp:54-56`) to `NotApplicable` (exit 3), so a
  "declared but not built" feature is never reported as a failure.
- **One progress vocabulary, end to end.** §2.16 and F15-F17 say the loader, kit and commands all speak
  `vn::progress::ProgressRange`; §9.1 says "Progress and cancellation now have ONE vocabulary end to end". The kit
  documents `convert` as a three-band scale (§4.1: load `[0,0.1]`, processing `[0.1,0.9]`, export `[0.9,1.0]`).
- **Selection is view state, addressed by a model index.** §2.12, `meshstudio-editing.md` §2.2 and
  `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md` keep the document clean: a part selection is a
  node index, a triangle selection is `(entry index, triangle ordinal)`, both owned by `ModelRenderView`, both cleared
  on content change because the ordinal renumbers. Stable ids are explicitly deferred (backlog M13).
- **Dirty is a fact but not a gate.** `ModelDocument::commitChange()` marks dirty and broadcasts `changed` once
  (`:215-219`); `canClose()` unconditionally returns true (`:148-151`) and N5 explains that a dirty viewer may close
  because there is no write-back source. Save and undo are backlog M5.
- **One document, one view, one device.** `ModelRenderView.hpp:135-145` states "one document = one view = its own
  resource", its own `RenderControl`, session, device and scene, with no device-count limit.

## 3. Findings

### S1 (medium): `implemented` is a three-state concept with no producer

`OperationResult::implemented` defaults to `true` (`kit/sdk/meshstudio/kit/Operation.hpp:30`). The design devotes
§2.5, P3 and several ADR clauses to the third state, and `commitModelEdit()` has a dedicated branch for it
(`commands/ModelCommandSupport.hpp:54-56`). But a whole-tree search for an assignment finds only two kinds of site:
`kit/src/RunOperations.cpp:36` (propagating a step's value) and `tests/test_gui/MeshStudioTest.cpp:473` (a fixture
constructing a fake unimplemented operation by hand). None of the four built-in operations ever returns
`implemented == false`: `SimplifyOperation::apply`, `GenerateNormalsOperation::apply`, `DeleteTrianglesOperation::apply`
and `MergeOperation::apply` each call a function that exists in this build. `runOperations()` initialises the field to
true (`RunOperations.cpp:16`) and can only set it false from a step that nobody produces.

So the "declared but not built" state - the exit-code-3 distinction, the greyed GUI reason, the P3 trap, the D14 note
that cancellation is not folded into this field - is a complete semantic apparatus for a condition this product cannot
reach. This is the opposite of a missing feature: it is an abstraction built ahead of a need that was then satisfied a
different way (a feature is either in the catalogue and works, or absent from it and unregistered). The cost is not
runtime, it is the design surface: a reader of `meshstudio.md` §2.5 must learn a three-valued contract whose third
value has no meaning in the tree.

**Options, for the owner.** (1) Keep it and state where it is offered: a sentence in `Operation.hpp` and §2.5 that
the field is the SDK extension point for an out-of-tree operation whose implementation is conditional, so the
semantics belong to consumers even though no in-tree producer exists. (2) Remove the third state - `ok`, `changed`,
`message` only - and delete the P3 trap and the mapping branch; a declared feature that is not built should not be
registered. (3) Give it a real producer: register a catalogue entry behind a build flag whose `apply()` returns
`implemented == false`, and pin the exit-3 path with a command-level test rather than a hand-built result. The peer
material in §4 says (1) is how descriptor catalogues behave when a plugin is absent; (2) is the honest shape for a
closed product.

### S2 (medium): the `Operation` abstraction has one real consumer, and it is not a command

`Operation` and its four subclasses are presented as the product SDK - "configure a step once and apply it to several
models" (§2.15, `Operations.hpp:34-38`, F14/T21-T23). In the shipped production path they have exactly one consumer:
`kit/src/Convert.cpp:68-84` builds a `SimplifyOperation` and a `GenerateNormalsOperation`, wraps them in
`unique_ptr`, borrows them into a `span` and runs them once through `runOperations()`. The other two operation classes
(`DeleteTrianglesOperation`, `MergeOperation`) have no production caller at all.

Every command bypasses the abstraction. `SimplifyCommand.cpp:94-96`, `GenerateNormalsCommand.cpp:67`,
`DeleteTrianglesCommand.cpp:52` and `MergeCommand.cpp:88` call the free functions
(`kit::simplify` / `generateNormals` / `deleteTriangles` / `mergeNodes`) directly; `simplify` even re-implements the
two-stage progress split around the free function instead of going through `SimplifyOperation`. The tests (T21-T23)
exercise the layer thoroughly, which is why the coverage number looks healthy while the product does not use it.

This is a legitimate SDK decision - a layer may exist for the third-party plugin the design anticipates - but it
should be stated as such. §2.8 calls `runOperations()` "the ONE implementation" of a sequence and §2.15 calls the
object the way a C++ consumer composes work; neither sentence is true of the four commands that users actually click.
A future change to an operation's options can therefore pass T21-T23 and still miss every GUI path.

**Options.** (a) Declare the layer SDK-only in `Operations.hpp` and §2.15, and stop describing it as the product's
sequence driver; keep `convert` as its single internal consumer. (b) Make the four commands consume it - a command
configures its `Operation` from the parsed arguments and calls `runOperations()` on one operation, which also gives
S1's `implemented` field a natural route to `commitModelEdit()`. (c) Collapse the layer to free functions plus a
`std::span` of callables for `convert`, if no external consumer materialises before the next product uses the kit.

### S3 (high): `convert`'s three-band progress is inert in every shipped path

`Convert.cpp:48-103` implements the advertised three-band scale carefully: one `ProgressScope` over the caller's
range, `scope.next(0.1)` for the load, `scope.next(0.8)` for the processing chain, and `scope.complete()` after the
write returns. §4.1 records the bands as a contract and §9.1 uses end-to-end progress as a headline.

The command never gives it a range to report into. `ConvertCommand.hpp:39-42` returns `CommandFlags::None`, and
`ConvertCommand.cpp:153-156` says so in its own comment: "not LongRunning today, so the surface is inert and the kit
call runs unobserved". `context->progress()` is therefore inert, the empty range the kit receives makes every
`scope.next()` a no-op, and no progress bar, cancel button or task-list row exists for the one command that does a
full read-process-write cycle on potentially large files. The three bands are exercised only by kit tests with a
hand-built range (`MeshOperationsTest.*`). `export` is acknowledged as the other non-`LongRunning` case (§2.16).

This is the clearest case in the product of a contract written at the kit boundary and never honoured at the
application boundary. It is also the case with the largest user impact: `simplify` and `open_mesh` got the worker hop,
the two-stage scale and the cancel button (F15/F16); `convert`, which does both jobs plus a write, did not.

**Options.** (1) Make `convert` `LongRunning` and give it the same worker hop as `simplify` - the export has no loader
seam today (§2.16), so the install band would be the write on the application thread, which is exactly the shape
`open_mesh` uses for its install stage. (2) If the write must stay synchronous, state in §4.1 and §9.1 that the bands
are a kit-level contract observed by direct C++ callers only, and stop presenting end-to-end progress as delivered for
the batch command. (3) Add the loader-style progress/cancel seam to the exporter (a framework change) so the export
band reports real bytes; that is the only option in which the last 10 % is meaningful.

### S4 (medium): dirty is written but never read - a "studio" with no save and no undo

`commitChange()` recounts, calls the base to mark dirty and broadcasts `changed` (`:215-219`); the view rebuilds and
the panel re-reads. But `isDirty()` has no consumer in the close path: `canClose()` returns true unconditionally
(`:148-151`), N5 calls this out, and M5 is the trigger-gated plan to add save/undo and tighten the gate. The product
therefore keeps one half of a document concept - "this content changed" - and omits the other half - "so do not lose
it" and "so you can go back".

The peer set in §4 is unanimous here: MeshLab has a project format and an undo tree; Blender has `.blend` and typed
undo steps; CloudCompare, which explicitly has no undo, still tells users to save BIN checkpoints because the entity
tree alone does not protect edits. MeshStudio's only persistence is `export`, which writes a new file and deliberately
does not clear dirty or change the source (§2.4). An edit session has exactly one irreversible direction.

To be precise: this is not an overlooked bug - M5 names it and the design explains why (no write-back source yet). It
is recorded here because a "framework and concept" review of the reference product should say plainly that the
document model is currently a viewer's model with an edit verb attached, and that the ADR promising bounded shallow
snapshots (`ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md`) has no implementation. The undo rule in
that ADR - an Undoable command replaces entries, never mutates a shared mesh - is already at odds with
`generate_normals --mode smooth`, which mutates in place (§3 S8).

### S5 (high): three edit commands cannot run in the CLI front end, because selection is view state

§1.4 claims all three front ends run the same operations, and `ADR-2026-12-01-meshstudio-cli-and-operations.md` chose
a CLI so scripts and the GUI share one body. But the edit commands read their target from a `ModelRenderView`:

- `DeleteTrianglesCommand.cpp:30` declares `needs_view = true`, and `:36-39` refuses with `NotApplicable` when
  `targetView()` is not a model view. A console host has no view and no mouse, so there is no way to produce a
  `TriangleRef` set - the command is unreachable in `meshstudio-cli`.
- `FrameSelectionCommand.cpp:29` likewise declares `needs_view`; without a view there is no `selectedNode()`.
- `MergeCommand.cpp:74-85` accepts `--scope model` in a headless host, but the default `--scope selection` needs a
  view and a selected node; the CLI can only run the model-wide half.

The root cause is the deliberate choice in `ADR-2026-12-04-meshstudio-editing-addresses-model-elements.md` and §2.12:
selection is view state, not document data. That keeps the document clean and costs no undo entry (G13), and it is a
defensible trade for the GUI. Its unstated consequence is that the product's own headless front end cannot perform
element editing at all - and the CLI is the front end meant for automation, where "delete these triangles" is exactly
the useful operation. The peers avoid this by putting selection where a non-GUI caller can set it: MeshLab keeps
selection flags on the mesh with a separate revision; Blender passes selection in the operator context and exposes it
to background Python. There is no kit-level way to express "delete these refs" from a script today, even though
`kit::deleteTriangles()` takes a plain `span<TriangleRef>` and would be happy to receive one.

**Options.** (1) Narrow the claim: state in §1.4/F8 that the shared operation set is open/simplify/normals/export/
convert and that view-addressed edits are GUI-only. (2) Add explicit selection parameters to the edit commands
(`--triangles` as a value list, `--node` as an index) so a headless caller can supply what the view supplies; the kit
already has the data shape. (3) Promote selection to document state with its own revision (the MeshLab/Blender move),
which also addresses S6 and S4's undo story but reverses a current ADR and reopens the "selection dirties the
document" question.

### S6 (medium): no stable identity, so a selection cannot survive an edit

`TriangleRef` is `(entry index, triangle ordinal)` (`Operations.hpp:323-326`), and both parts of that address are
revision-local. The docstring says so (`:320-321`), §2.12 says so, and M13 is the trigger-gated plan for stable ids.
The ordinal is renumbered by a delete; the entry index is unstable too: `DeleteTriangles.cpp:142-165` prunes empty
entries and rebuilds every node's `meshes` list through `entry_map`, and `mergeNodes` prunes entries as well. So after
any edit, a previously valid address can point at another mesh's triangle, not merely at a stale ordinal.

The view handles this by clearing the selection on every content change (`ModelRenderView.hpp:1059`, and the
`changed` rebuild in `:1048-1072`), and the kit's `deleteTriangles` ignores out-of-range refs (`DeleteTriangles.cpp:
114-121`) - so there is no wrong-triangle delete today. But the user-visible consequence is that there is no
"select → delete → select again nearby" workflow and no way for undo to restore a selection; a face selection is a
one-shot gesture tied to one exact revision. The peers make selection a first-class, revisioned attribute precisely
so it survives edits and is cheap: MeshLab keys snapshots on `(meshId, geometryRevision, kind, revision)` and stores
selection as a delta layer; Blender keeps element identity inside the Edit-Mode BMesh. This review does not recommend
reversing the ADR - M13 already records the trigger - but it does say that the current shape makes any later
scripting, undo or "grow selection" feature (M10) start from zero identity.

### S7 (medium): the base `Operation` cancel contract contradicts `generateNormals` and `runOperations`

`Operation.hpp:88-89` states a general rule: "An operation that polls the range must leave the model in its pre-run
state when it stops: a cancelled run is 'nothing happened', not 'half the model was rewritten'." `simplify` follows
it - entries are staged and written back only after the whole run completes (`Simplify.cpp:353`, `:433-451`).
`generateNormals` documents and implements the opposite: "a run cancelled part-way keeps the meshes it already
authored" (`Operations.hpp:294-296`), and `Normals.cpp:157-166` writes back the flat-mode entries precisely so the
completed meshes survive a stop. `runOperations` has a third answer: it stops at a cancelled step but keeps every
earlier step's change (`Operations.hpp:418-421`, `RunOperations.cpp:46-49`).

Each behaviour has a reason - an all-or-nothing rebuild for clustering, per-mesh consistency for normals, cumulative
work for a chain - and the per-function docstrings are honest. The defect is the one sentence in the base class that
promises a single rule to an SDK consumer who only reads `Operation::apply()`. A third-party operation written to
that sentence would be correct and still behave differently from a built-in one. This should be settled at the
interface: either define cancellation as "the caller owns what happens to partial work" and let each operation report
`changed` (which they already do), or give the base a `commit` verb and require all cancellations to be all-or-nothing.
For the record, Blender's operator contract is the strict form: a mutating operator returning `CANCELLED` must roll
back or report `FINISHED`, so the undo stack is never left ambiguous.

### S8 (low/medium): one document = one device, by design and without a stated cost

`ModelRenderView.hpp:135-145` makes the trade explicit and deliberate: one document owns one view, one
`RenderControl`, one session, one device and one scene; "opening ten documents really builds ten devices". The reason
is per-document camera and render state isolation, and it is a clean answer to the appfw one-view contract. The cost is
unstated in the design pages: N documents mean N devices, N pipeline sets and N copies of geometry uploaded, and there
is no way to put two views of one model side by side (compare meshes, one overview and one detail) because the model
is the unit of view creation, not a document resource.

MeshLab 2 (§4) made the opposite choice for the same problem: one document, multiple `RenderWidget`s, and a shared
GPU cache keyed by `(QRhi, mesh, product, revision)` so a render-mode change or a second view reuses buffers. Both are
valid; the point of a review is that `meshstudio.md` does not record the trade or its trigger. If the product stays a
"studio" that users compare models in, this is the frame-layer decision most likely to be revisited, and §9.2 should
say what would trigger it (a second visible view, or measured device pressure with several documents open).

### S9 (low): Chinese source comments in a product whose ADR chose English as the source language

`ADR-2026-11-02-english-source-language.md` chose one source language and states in Consequences that "the source has
one language only: UI text, logs, exceptions, configuration keys and command names are all English, and Chinese
appears only in catalogues"; its Background names "a reader has to switch between them" as the problem being solved.
Seven plugin-layer files carry large Chinese comment blocks - `MeshStudioPlugin.cpp`, `MeshStudioPlugin.hpp`,
`ModelDocument.hpp`, `ModelInfoPanel.hpp`, `ModelRenderView.hpp`, `StructurePanel.hpp`, `TestModelData.hpp` - while the
kit layer, the CLI/GUI front ends and the design pages are English. This is not a translation violation:
`check_translations` guards `translate()` strings, and those are English. It is a consistency drift in the same sense
the ADR describes, now inside one product rather than between two channels. Either scope the ADR sentence to
user-visible strings (the decision text is about strings, the consequence sentence overreaches) or finish the
inversion in the plugin comments.

## 4. How the peer material was checked

The design pages invoke MeshLab as the reference behaviour twice (`meshstudio.md` §1.1, `meshstudio-editing.md` §1.1),
so this round checked the current peer state instead of restating that claim:

- **MeshLab (meshlab2 devel design docs) - source checked directly.** The raw `docs/design/data_model.md` at commit
  `fa3ca0c6` was fetched and read. Confirmed verbatim: the `Document` is single-document/multi-view; each `MeshEntry`
  carries `meshId`, `geometryRevision`, `materialRevision`, `selectionRevision`, `colorRevision`, `scalarRevision`;
  revisions come from one monotonic document counter; history is "a tree, not a flat stack", restored directly by
  `jumpToUndoNode` rather than by replay; selection/colors/scalars are `MeshAttributeLayer`s held as deltas against a
  shared geometry copy, so a selection-only change costs one layer, not a mesh copy; and "undo learns what changed from
  the revisions, never from the descriptor or the mesh contents".
  **Caveat recorded**: these are the devel-branch rewrite's design documents, not the shipped MeshLab 2025.07 code;
  the repository's README marks parts of them as proposals. They are used here as "where MeshLab is heading", not as
  "what its users have today".
- **Blender (developer docs / bpy API) - source checked through the search summary.** Operator properties double as
  undo/redo arguments and UI fields; `poll` / `execute` returning FINISHED/CANCELLED; modifier evaluation works on a
  copy and never mutates canonical DNA; `context` and `temp_override` carry "what is acted on" as data; background mode
  runs the same operators from Python. Used in S4, S5, S6 and S7 only at this level; no claim about a specific Blender
  version's implementation is made.
- **CloudCompare (official forum / wiki) - maintainer statement quoted.** "There's no 'undo' function" (forum topic
  1257, maintainer reply 2015, repeated 2025); the mitigation is structural - operations spawn child entities and BIN
  files are checkpoints; the CLI is an ordered command state machine. Used in S4 only. Any claim of a `QUndoStack`
  based undo in CloudCompare was rejected as unsupported, following the source's own warning.

What does NOT transfer from the peers is recorded in §5; in particular this review does **not** propose importing
MeshLab's vcglib flag-and-adjacency mesh, a filter-graph language or a Python scripting host - the product's ADRs
reject all three (`D7`, `D6`, `ADR-2026-12-01` workbench).

## 5. What does NOT transfer

- **The editable mesh kernel.** MeshLab's `TriMesh` carries per-element flags, adjacency and quality scalars; here
  `models::Mesh` is a GPU-facing channel set with no half-edge structure, by an explicit decision
  (`meshstudio-editing.md` §1.1, ADR-2026-12-04). S5/S6 must be solved with the model's own vocabulary - a span of
  `TriangleRef` in a command declaration, or a revision on the entry - not by importing vcglib.
- **A filter graph or scripting host.** The peer strength is descriptor-driven composition; MeshStudio already takes
  the one transferable part - parameters declared once drive the generated form, the CLI parse and the usage (§2.14) -
  and `convert`'s fixed chain plus the REPL is the stated alternative (D6, N4). Nothing in S1-S9 asks for a graph.
- **MeshLab 2's undo tree as a whole.** Its byte-budgeted, delta-layered history is a large subsystem. The product's
  ADR already picked a smaller answer (bounded stack of shallow models, O(#entries)); S4 asks only that the chosen
  answer exist, not that it be replaced.
- **CloudCompare's "result is a new child" default.** Useful for analysis tools, but MeshStudio's model has no
  concept of an output entity and its editing ADR requires in-place entry replacement. S4/S6 do not depend on it.

## 6. Proposed order

For the owner; none of these was changed in this round.

1. **Decide S3 first** - it is the only finding where a fully written kit contract is invisible to users. Making
   `convert` `LongRunning` (option 1) closes the gap and gives S1's `implemented` branch a command path if option (b)
   of S2 is also taken.
2. **Settle the front-end claim (S5)** - narrow §1.4 or add explicit selection parameters. The narrow wording is a
   one-line documentation change; the parameter option is a small command change and makes the CLI genuinely useful
   for edit scripts. This is the finding most likely to surprise a user.
3. **Resolve the base cancel contract (S7)** - one sentence in `Operation.hpp`, whichever way. Cheap to fix, costly
   to leave ambiguous for SDK consumers.
4. **Price S2 and S1 together** - they are the same question (is this an SDK layer or a product layer?). A single
   decision - "SDK only, one internal consumer" or "route commands through it" - resolves both consistently.
5. **Record the deferred concepts** - S4 (save/undo, already M5), S6 (stable ids, already M13) and S8 (one-device
   trade and its trigger). These need an owner decision on wording/trigger, not code in this round.
6. **S9** - scope the ADR sentence or finish the comment inversion; housekeeping.

If this were turned into backlog entries, S3 would be one `M#` item (convert long-running), S5 one (headless element
selection) and S7 one (cancel contract); S2/S1 should be a single decision item, not two.

## 7. Verification commands

All read-only; run from the repository root.

```bash
git rev-parse --short HEAD                                  # fcfdc9ca at time of writing
python3 scripts/check_ai_docs.py --strict                   # index and live-page references
grep -rn "\.implemented\s*=" src/apps/meshstudio tests      # S1: only RunOperations + one test fixture
grep -rn "SimplifyOperation\|runOperations" \
  src/apps/meshstudio/plugins src/apps/meshstudio/cli src/apps/meshstudio/gui   # S2: zero command consumers
grep -n "flags\|LongRunning\|inert" \
  src/apps/meshstudio/plugins/meshstudio/src/commands/ConvertCommand.{hpp,cpp}  # S3
grep -rn "needs_view" src/apps/meshstudio/plugins/meshstudio/src/commands/       # S5
grep -rnP '[\x{4e00}-\x{9fff}]' src/apps/meshstudio --include=*.hpp --include=*.cpp  # S9
```

Peer check (done once for §4; not needed to re-run for the findings):

```
https://github.com/cnr-isti-vclab/meshlab2/raw/fa3ca0c6b4d98cd47ad25ea3942802412ac63977/docs/design/data_model.md
```
