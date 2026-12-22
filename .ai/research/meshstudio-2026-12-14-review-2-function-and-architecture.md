# MeshStudio review 2: the function surface and the architecture behind it

> **Status**: draft, non-authoritative - a working record. §2 is the function audit, §3 the architecture audit, §4 the
> findings, §5 the peer comparison, §6 what does not transfer, §7 the proposed order, §8 verification commands. This
> round changed no file outside this page and its index entry. Every finding is a decision left to the owner.
> **Last verified**: 2026-12-14, tree `fcfdc9ca` on `dev`. No source file was modified.
> **Scope**: review 1 judged concepts (`implemented`, `Operation`, progress, selection identity, undo). This round asks
> two different questions: **FUNCTION** - what can a user actually do, command by command, and is the catalogue
> coherent from the GUI, the CLI and the plugin's own policy? **ARCHITECTURE** - are the dependency boundaries, the
> ownership of state, the content seam and the extension points (opener/view/panel/ribbon/backstage) arranged so a
> second product can copy the template without copying MeshStudio? The algorithms and their numerical correctness are
> out of scope; the graphics/appfw/async layers have their own review series.
> **Sources**: every command under `plugins/meshstudio/src/commands/`, `MeshStudioRibbon.cpp`, `MeshStudioBackstage.cpp`,
> `MeshStudioPlugin.{cpp,hpp}`, `ModelRenderView.hpp`, `ModelDocument.hpp`, `ModelPayload.hpp`, `MeshFileOpener.hpp`,
> `ModelRead.hpp`, `StructurePanel.hpp`, `ModelInfoPanel.hpp`, `src/apps/meshstudio/{kit,gui,cli}/CMakeLists.txt`,
> `src/apps/meshstudio/CMakeLists.txt`, `src/viz/graphics/src/SceneBuild.cpp`, `tests/test_gui`, `tests/test_cli`,
> the three design pages and the product ADRs.
> **Backlog**: `../backlog/meshstudio.md` - this round adds no entry; §7 lists what it would add, for approval.
> **Numbering**: `T#` is this page's own set (review 1 used `S#`; the design pages' `F#`/`C#`/`R#`/`N#`/`D#`/`T#`
> and the backlog's `M#` keep their own meaning - note the collision with the design pages' `T#` is local to this page).
> **Rule of evidence**: every finding names a `file:line` or a quoted design sentence; peer claims carry the source
> check described in §5.

## 1. Why this round is needed

Review 1 found that several advertised concepts were hollow. A reader could reasonably ask the complementary
question: *if the concepts are fixed, is the product functionally complete and architecturally clean?* The two
questions are independent. A product can have a perfect `ProgressRange` seam and still ship a command catalogue with
a test-model command in production; it can have a correct `Operation` abstraction and still put the wrong layer in
charge of document state.

This matters beyond MeshStudio because `apps-product-template.md` names it the reference implementation. Any
structural habit here - how a payload becomes a document, how a view binds to a document, where the plugin's
widget contributions go - is a habit the next product inherits. The peer set is used the same way as in review 1:
MeshLab 2's design docs were fetched and read directly; Blender and CloudCompare are used at the level their official
documentation supports.

The conclusion first: **the function catalogue is coherent and the architecture is genuinely well-layered - kit has no
Appfw/Graphics dependency, the content seam has one door, and capability gating is honest.** Against that, four
functional issues and four architecture issues are worth settling: a production-visible test command (`T1`), an export
catalogue that makes format a parameter-set rather than a value (`T2`), a disabled undo signal carried by an urgent
"reload is the way back" UI claim (`T3`), and selection as the only edit-input vocabulary (`T4`); on the architecture
side, a document that owns mutable state but no history (`T5`), one view per document with no shared resources
(`T6`), a factory seam that registers a view only when a render capability exists (`T7`), and a plugin that installs
its own policy while a separate policy object decides its surface (`T8`).

## 2. The function surface, command by command

Ten commands are registered (`VN_DECLARE_COMMAND` in `commands/`):

| Command | Surface | Reads | Function |
|---|---|---|---|
| `open_mesh` | Backstage Open, CLI/REPL | path | LongRunning read on a worker; creates a document |
| `open_test_model` | CLI / tests only | (none) | generates a cube or grid, opens a document |
| `reload_document` | Edit tab / CLI | current document's source | LongRunning re-read; `adoptSourceModel()` |
| `simplify` | Edit tab / CLI | current model + ratio | LongRunning clustering on a worker |
| `generate_normals` | Edit tab / CLI | current model + mode | in-place normals (smooth mutates, flat replaces) |
| `delete_triangles` | Edit tab | view's triangle selection | in-place index rebuild |
| `merge` | Edit tab / CLI | node selection or whole model | flatten subtrees into one node |
| `frame_selection` | Edit tab | view's node selection | aims the camera at the part's box |
| `export` | Backstage Export / CLI | current model + format/spelling | writes a new file, leaves source/dirty alone |
| `convert` | CLI / kit | in/out paths + options | headless load → process → write |

The GUI surface is deliberately small: one Edit tab (Document: reload; Mesh: simplify, normals, delete, merge, frame)
plus two Backstage pages (Open, Export). Everything else - camera navigation, docking, tabs, display mode - is the
shell's, by an explicit decision (`MeshStudioRibbon.cpp:50-52`). This is a coherent division: the product contributes
content verbs; the shell owns presentation verbs. The panel side adds a Structure dock (pre-order node list, per-part
visibility, selection, size) and a Model Information dock (counts). So the functional question is not "why so few
buttons" but "are the verbs complete for the workflow the design promises".

## 3. The architecture, layer by layer

- **Kit** (`kit/CMakeLists.txt`): `vn_add_library(KIT_TARGET_NAME Kit)`, `PUBLIC vn::Models vn::MeshIO vn::Progress`,
  `PRIVATE vn::Geom`, and the comment states the invariant: "the kit states no dependency on vn::Appfw or vn::Graphics,
  and a link line that grows one is the finding, not a build detail". This is the product's strongest architectural
  fact and it holds in the code: `Operations.hpp` includes only models/meshio/progress/math/io/String.
- **Content plugin** (`plugins/meshstudio`): owns `ModelDocument` (a `ContentDocument`), three payload openers,
  a view factory registered by document type, two dock panels and two shell contributions. It is the only module
  that knows documents and widgets.
- **Front ends** (`gui/main.cpp`, `cli/main.cpp`): 33 and 23 lines. They state identity and call the shared
  `runCliFrontEnd` / GUI boot; neither names a command. The product's meaning lives once, in the plugin.
- **Content seam**: `MeshPayload` (a mesh) / `MeshFilePayload` (a path) / `LoadedModelPayload` (an already-read model)
  are three doors into one document type. `MeshFileOpener.hpp` re-applies the viewer acceptance rule at each door,
  so a producer cannot bypass it. `open_mesh` runs the read on a worker and installs through `LoadedModelPayload`,
  so the document is created on the application thread (`meshstudio.md` §2.17).
- **View binding**: one `ModelRenderView` per document, created by the view registry on `ModelDocument::kTypeId`;
  it owns its own `RenderControl`, session, device, scene, camera and selection state, and subscribes to the
  document's `changed` signal (`ModelRenderView.hpp:174-188`, `:208-211`).
- **Command/UI binding**: ribbon buttons and Backstage entries are built from command names through
  `buildCommandGroup` / `addBackstageCommand` with a `CommandPolicy`, so enablement, tooltip and click all follow the
  registration, not a second source (`MeshStudioRibbon.cpp:22-25`, `MeshStudioBackstage.cpp:31-34`).
- **Capability gating**: `MeshStudioPlugin::load()` registers the document surface and commands unconditionally, but
  installs the view only with `Widgets`+`Render`, panels/ribbon/backstage only with `Widgets`, and file-launch
  subscription only with `Widgets` (`MeshStudioPlugin.cpp:53-75`). The console host can therefore reach every
  document-level command without building a single widget.

This is a genuinely clean layering. The findings below are about what the layering *does with* its state, not about
misplaced dependencies.

## 4. Findings

### Function

#### T1 (medium): a test-model generator is a production command

`OpenTestModelCommand` (`u8"open_test_model"`) is compiled into the shipped plugin. Its body picks a cube or a grid
by counting already-open model documents (`OpenTestModelCommand.cpp:40-57`) and opens it as a real `ModelDocument`.
It is not referenced by any ribbon, Backstage page or user document; its only callers are tests. But commands are a
catalogue: a registered command is discoverable through `--list-commands`, callable from the CLI and available to any
plugin that knows the name. It therefore exposes a "make a fake model" verb in a product that otherwise treats a
document as something read from a file, with a deterministic shape that depends on how many documents happen to be
open. CLI help and `--list-commands` present it with a straight face next to `open_mesh`.

The usual justification is that the test seam must reach the real plugin, and review 1 noted that `test_gui` does not
load the plugin, so some in-plugin seam is needed. That is a real constraint, but the fix is to make the seam
conditional - register the command only in a test build, or expose a production `open_model` that accepts a
`models::Model` payload and have tests construct the geometry themselves - not to ship a command whose behaviour is
"generate sample data". MeshLab's filter catalogue is plugin-discovered; a test filter is not in the shipped list.

#### T2 (low/medium): `export` encodes the format in parameter SETS, so "which format" is a set choice, not a value

`ExportCommand::parameterSets()` builds one `CommandParameterSet` per writable format, each with its own
`output` parameter restricted to that format's extension (`ExportCommand.cpp:31-47`, `:68+`). This is a legitimate use
of the framework's multi-set form - a set narrows the parameters that follow from a choice - and it gives a nice file
dialog filter. But it means the format is expressed as *which set you invoke*, not as a `format` argument, while
`convert` has an explicit `format` Choice (`ConvertCommand.cpp:53-57`). Two commands that write a file state the same
fact two ways.

The cost shows up in composition: there is no single "export this model in that format" call shape whose arguments
a caller can build once; a script must know the set spelling. `convert` already has the `format` value and
`kit::resolveFormat()` as the single rule (§2.4), and its result names `format` (`ConvertCommand.cpp:86-99`). The kit
side is consistent; only the GUI-facing command splits. If the framework's parameter sets are the intended way to
bind a file extension, this should be stated as the product's export vocabulary rather than left as an incidental
difference from `convert`. Peer check: Blender's `bpy.ops.wm.save_as_mainfile(filepath=..., ...)` keeps the path as a
value and derives format from an explicit `file_format`/extension argument, not from choosing a different operator.

#### T3 (medium): the UI calls reload "the way back out of an edit" while undo is disabled

`MeshStudioRibbon.cpp:27-29` orders the Document group first because "reload is the way back out of an edit whose
result is not wanted". `ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md` and backlog M5 plan undo with
`CommandFlags::Undoable`; until then all edit commands return `CommandFlags::None` (`MergeCommand.hpp:32-35` and its
peers). So the only recovery from a bad simplify/delete/merge is to re-read the file from its source - which a
memory-payload document does not have (`meshstudio-reload.md` §3.3: `open_test_model` and in-memory opens record no
source, so they cannot be reloaded at all). For those documents there is no way back at all.

This is a function gap, not just a missing feature: the product ships destructive edit verbs, tells the user where to
undo, and the named route is unavailable for a class of documents the product itself creates. Review 1 recorded the
absence of undo as S4; the additional point here is that the *surface makes a promise the state model cannot keep*.
Either the label/ordering should say "reload from source (when there is one)" and the edit buttons should warn, or
the minimal undo (one-step snapshot of the model pointer) should land before the editing tab is advertised.

#### T4 (medium): selection is the sole input vocabulary for editing, and it is view-only and exclusive

Every edit command takes its target from `ModelRenderView`: `delete_triangles` takes the triangle set, `merge
--scope selection` and `frame_selection` take the node index. There is no command-level way to say *which* triangles
or *which* node: no `TriangleRef` list parameter, no node index parameter. The view's two selections are mutually
exclusive by construction (`selectNode()` calls `clearTriangleSelection()` at `:669`; `selectTriangle()` calls
`clearSelection()` at `:786`, and `selectAt()` enforces the Ctrl-chord at `:729-762`). So a user cannot, for example,
keep a part highlighted while toggling faces inside it, or supply a face set from a script.

Combined with review 1 S5 this is the central functional limitation: the editing model has one input channel, that
channel lives in a widget, and it comes in two flavours that cancel each other. MeshLab makes selection an attribute
of the mesh with its own revision and exposes "select by quality/expression/non-manifold" as ordinary filters;
Blender passes selection in the operator context and can override it. A mesh studio at this stage need not implement
selection filters, but the command vocabulary should be able to *name* a selection, so a batch script can delete a
face set and a future "select similar" command can produce one without a new UI concept.

### Architecture

#### T5 (medium): `ModelDocument` owns mutable state and a dirty flag, but no history - so every edit is a one-way door

`ModelDocument` holds the `intrusive_ptr<Model>` plus cached `vertices_/triangles_/parts_`, and exposes `model()` as a
mutable raw pointer (`:192-205`). Commands mutate through that pointer and call `commitChange()`; `replaceModel()` and
`adoptSourceModel()` swap it. There is no snapshot, no undo stack, no revision on the document - the cached counts are
the only derived state. This is a deliberate, documented scope choice (`meshstudio.md` §9.2, M5), and the ADR picked
the eventual shape (bounded stack of shallow models). Architecturally the seam is ready: `Operation` replaces entries
rather than mutating shared meshes in three of four cases, which is exactly what a shallow snapshot needs. The one
exception - `generate_normals --mode smooth` mutates a mesh in place (`Normals.cpp:148`) - is already named in M5 as
the operation that must grow `cloneMesh()`.

The finding is about *where* history will live. In MeshLab 2 history is owned by `Document` (`DocumentUndoManager` in
the authoritative model) and revisions live on each `MeshEntry`; in Blender the undo stack is a core subsystem driven
by operators. MeshStudio's document is a `ContentDocument` with derived counts; if history is added as a plugin-side
stack keyed by document, the "authoritative model" claim of appfw's document model splits in two. The product should
decide now whether the future stack belongs to `ModelDocument` (and thus to the content plugin) or to a framework
extension, before commands are written on the assumption that `model()` is always directly mutable.

#### T6 (medium): one view per document means resources scale with documents, and two views of one model are impossible

`ModelRenderView.hpp:135-145` declares the equation and review 1 recorded it as S8: each document gets its own
`RenderControl`, session, device, scene, camera, selection and visibility state. There is no shared geometry cache
and no way to open a second view of the same document - the view factory is keyed by document type, and the appfw
host creates one view per document. Opening N documents costs N devices and N copies of each distinct mesh's GPU
buffers.

Architecturally this is the *opposite* of MeshLab 2's single-document/multi-view split, where `Document` owns a
shared `MeshGpuResourceCache` keyed by `(QRhi, mesh, product, revision)` and each `RenderWidget` owns only cameras,
render modes and overlays. The design's reason - per-document camera isolation - is sound, but it conflates two
different things: "a view is an instance of looking" and "a document is a unit of ownership". The clean generalization
is to let several views bind one document and share the geometry cache; then per-view camera isolation remains and N
copies disappear. This is a larger change than this review proposes; it is recorded so the template does not freeze
the 1:1 assumption into appfw.

#### T7 (low): the view seam is registered behind a capability check, so a headless host can never offer a view to a command

`MeshStudioPlugin::load()` calls `registerView()` only inside the `Widgets` branch, and `registerView()` itself
returns unless the app is a `GuiApplication` with a registry (`MeshStudioPlugin.cpp:63-66`, `:120-138`). That is honest
capability gating - a console host has no widgets, so registering a view factory there would be a lie. The subtle
cost is at the command boundary: `needs_view` commands are *registered* in every host but can only be answered in a
GUI host, so `--list-commands` advertises `delete_triangles` and `frame_selection` in `meshstudio-cli`, where they
are structurally `NotApplicable`. Review 1 S5 made the user-facing version of this point; architecturally it means
the command catalogue is not a capability catalogue - discovery cannot tell a caller whether a command is reachable
in this process, only whether it exists in the product. If appfw's `--list-commands` is meant as a machine contract
(the CLI tests treat it as one), the listing should state the requirement, not just the name.

#### T8 (low): policy is both a plugin dependency and a separate installation argument

`MeshStudioPlugin` declares `{ u8"app_shell" }` as its dependency (`:275`) and its `installRibbon`/`installBackstage`
take `app.commandPolicy()` from the application, then pass it to `installMeshStudioRibbon`/`installMeshStudioBackstage`
(`:197-208`). The shell's ribbon and Backstage are the plugin's dependency, so the policy object is, in this product,
always the shell's. Passing it explicitly is still the right seam - it keeps the product from reaching into the shell
for policy - but the design should say that a product's surface is decided by the *host's* policy, with the plugin only
proposing groups and pages. As written, a reader of `MeshStudioRibbon.cpp:22-25` ("THE PRODUCT'S POLICY DECIDES THE
SURFACE") and a reader of `MeshStudioPlugin.cpp:202` ("the shell's commandPolicy") get two answers to who decides.
This is a documentation-level ambiguity, cheap to settle: the product decides *what it offers*, the host decides
*what is shown*.

## 5. Peer check (what was actually verified)

- **MeshLab 2 (design docs, commit `fa3ca0c6`) - fetched directly in review 1, reused here.** Confirmed: single
  `Document` owns canonical meshes + `DocumentUndoManager` + shared GPU cache; `MeshEntry` carries stable `meshId`
  and per-aspect revisions; history is a tree with direct restore; selection is an attribute layer. Used in T4/T5/T6.
  Caveat from review 1 stands: these are devel-branch design documents, some parts marked proposals, not shipped 2025.07.
- **Blender (official developer docs / bpy reference, via the search summary)** - used only at documented level:
  operators receive context explicitly; `bpy.ops` properties are the undo/UI arguments; `save_as_mainfile` uses a
  filepath argument plus an explicit format choice. Used in T2/T4. No version-specific implementation claim is made.
- **CloudCompare (official forum/wiki)** - used in review 1 for "no undo, clone before operating"; not reused here.

What this review does **not** do: propose importing MeshLab's descriptor-driven filter catalogue, a Python scripting
host, or the undo tree whole. The product's ADRs reject the first two (D6, workbench) and chose a smaller undo shape (M5).

## 6. What does not transfer

- **The filter descriptor catalogue.** MeshLab's strength is a descriptor that yields a parameter form, a Python call
  and an undo record. MeshStudio's commands already get the form and the CLI parse from `CommandParameterSet` (§2.14),
  which is the transferable part. T4 asks only that a selection be *nameable*, not that a filter language be built.
- **A shared GPU cache.** T6 records the cost of the 1:1 view rule; the fix is a design decision with graphics-module
  implications, not something to copy from `MeshGpuResourceCache` wholesale.
- **Blender's context model.** T4 can be answered with a command parameter; a full `temp_override` context system is
  beyond this product's scope and contradicts the "kit knows no Appfw" boundary.

## 7. Proposed order

1. **T1** - remove or gate `open_test_model` before the product is published as the template; a one-line build
   condition or a test-only registration. Lowest cost, highest "does this look like a product" value.
2. **T3** - align the edit-tab wording/ordering with the actual recovery path, or land a one-step undo. A user is
   currently directed to a command that cannot work on a class of documents the product creates itself.
3. **T4 + review 1 S5** - decide one selection contract: either widen the command vocabulary to name a selection (and
   keep view state private), or promote selection to document data. This is the fork that determines whether a batch
   editor is possible.
4. **T5** - state where history will live (document vs plugin-side stack) in the ADR before more edit commands are
   added; the `Operation` replace-not-mutate rule is already the right seam.
5. **T6** - record the 1:1 view/device trade and its trigger in `meshstudio.md` §9.2; no code this round.
6. **T2 / T7 / T8** - documentation and catalogue polish; batch with the index changes if accepted.

If turned into backlog entries: T1 one `M#`, T3 one `M#` (or close M5), T4+S5 one decision item, T5 one ADR amendment;
T2/T6/T7/T8 are wording changes to existing pages.

## 8. Verification commands

All read-only; run from the repository root.

```bash
git rev-parse --short HEAD                                       # fcfdc9ca at time of writing
grep -rhoE 'VN_DECLARE_COMMAND\([A-Za-z]+Command, u8"[a-z_]+"\)' \
  src/apps/meshstudio/plugins/meshstudio/src/commands/ | sort     # T1: ten commands, one is a test generator
grep -n "commandPolicy\|app_shell" src/apps/meshstudio/plugins/meshstudio/src/MeshStudioPlugin.cpp   # T8
grep -n "one document\|one device\|no .*limit" \
  src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp  # T6
grep -n "clearTriangleSelection\|clearSelection" \
  src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp  # T4: exclusive selections
grep -n "CommandFlags::None" src/apps/meshstudio/plugins/meshstudio/src/commands/*.hpp  # T3
cat src/apps/meshstudio/kit/CMakeLists.txt                        # architecture: dependency boundary
python3 scripts/check_ai_docs.py --strict                         # index and live-page references
```
