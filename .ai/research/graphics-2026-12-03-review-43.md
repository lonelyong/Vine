# Review 43 — the concepts are sound, but the nouns, answer shapes and teardown boundaries are not one-to-one with types

Dated: 2026-12-03. Non-authoritative: this page records the audit and the design proposals
(`R43-1`..`R43-4`). Nothing here changes a normative design page, a header or a signature; the proposals
become work only when the backlog rows `T96`-`T99` fire.

Scope: the SDK (`src/viz/graphics/sdk`), the graphics implementation (`src/viz/graphics/src`), the host that
assembles a view (`src/fw/appfw/src/gui/SurfaceWindow.cpp`), and the `.ai/design/graphics-*` corpus. **Out of
scope by request**: performance. The CPU-submission and cold-start findings from the same reading are recorded
in the workspace memory note, not here. This round asks only: are the subjects, lifetimes, framework edges,
concepts and structure elegant, modern and clear? No benchmark, no sanitizer run, no code change.

Verified at **`6f462903`** (`git log --oneline -1`; the only untracked path is `.workbuddy-ai/`). Reviews 41
and 42 were read first; nothing those rounds closed is re-reported.

## 1. Method

1. Read the normative points that answer "what is a subject": `graphics-frame-pipeline.md` 2.1-2.11,
   `graphics-scene.md` 2.1-2.13, `graphics-threading.md` 2.1-2.21, `graphics-architecture.md` 2.1-2.21, and
   the open backlog (`graphics.md`).
2. Read the public surface of the four subjects a host meets first: `RenderEngine.hpp`, `SceneView.hpp`,
   `PassChain.hpp`, `RenderDevice.hpp`; then the implementations of their lifetime verbs (`RenderEngine.cpp`,
   `SceneView.cpp`, `ScenePublisher.cpp`, `SessionShape.cpp`).
3. Measured, instead of remembering:
   - `python3 scripts/measure_graphics_claims.py` → **104 SDK headers**, **167 public `bool` returns**,
     `RenderEngine.hpp` **1433 lines / 60 public signatures / 25 includers**, `test_graphics` 753 cases,
     `test_vk` 295 cases, 63 ctest suites.
   - Case-insensitive census of `session` in `src/viz/graphics/sdk/vine/graphics/*.hpp` → **81 matching lines in
     14 headers** (25 in `RenderEngine.hpp`, 20 in `RenderDevice.hpp`). The SDK directory contains **no**
     `Session*.hpp`; the only type with that stem is `src/viz/graphics/src/SessionShape.hpp`, an internal
     implementation unit.
   - `Frame*` census: the SDK exports `FrameContext`, `FrameDescription`, `FrameResult`, `FrameReport`,
     `FrameTable`, `FrameTimeline`, `FrameUpdate`, `FrameGate`, `FrameCounts`, `FrameProgress`, `FrameUploads`
     and two clock tokens; `src/viz/graphics/src` adds `FramePump`, `FrameRunner`, `FrameResources`,
     `FrameExpand`, `FrameHead` and `EngineFrame`. The design calls five of these "values" in
     `graphics-frame-pipeline.md` 2.11.
4. For each proposed change, asked three questions: what is the ONE owner of the fact, what would a modern peer
   do, and which option is rejected by `G8` because no consumer exists today.

## 2. What the review verified as sound

Recorded so a later round re-opens these on purpose rather than by accident.

- **The four-layer subject model is real, not prose.** `graphics-frame-pipeline.md` 2.1 gives each edge one
  verb (`publish`, `derive`, `execute`); the content side owns the mutable tree, the snapshot is a value, the
  derivation is pure, and only execution touches the device. This is the same shape modern frame graphs use,
  with the graph deliberately smaller (2.12).
- **Passes are data, not subclasses.** A pass is a declaration with a name, view, target, state, order and
  inputs; there is no `DrawKind::Custom` and no factory registry. Extensibility lives in data, which is the
  modern answer (Filament, WebGPU render passes) and satisfies `G8`.
- **The SDK/backend edge holds.** The SDK names no Vulkan type; the backend is reached by one ABI handshake;
  the ownership vocabulary is four spellings, not a private one per module (`copilot-instructions.md`,
  Ownership Vocabulary).
- **Teardown is a protocol, not a hope.** The frame interval holds the engine, a handle released on its own
  thread detaches instead of terminating, and a take-back is never refused (`graphics-threading.md` 2.19-2.21,
  R42-3). `~SceneView` drops callbacks, leaves the surface and releases adopted rows in that order
  (`SceneView.cpp:27-51`) — the order is stated where the crash it prevents would occur.
- **Residency by holdings is a decision, not an omission.** There is no LRU and no time window; an entry ends
  when no holder other than itself names it (`graphics-content-lifecycle.md` 2.9-2.10). A later round must not
  report "no eviction policy" as a defect.

## 3. Findings

Severity here is structural debt, not a runtime defect. "Class" follows the repository's
"Fixing a Finding" rule: a defect of one implementation, a rule the framework owns, or a gap with a trigger.

| # | One sentence | Severity | Evidence | G# / peer | Class | Batch |
|---|---|---|---|---|---|---|
| F1 | The framework's most-used scope noun has no type and no single definition, so lifetime rules are written against a word the reader cannot point to. | P1 | 81 lines in 14 SDK headers say "session"; no `Session*.hpp` exists; `graphics-frame-pipeline.md` 2.2 defines Session as device + backend + tables + cache + arena + thread while 2.7 says the SDK has no such type. | `G1` / `G4` / `G12`; UE's `FSceneInterface` and Filament's `Engine` name the owner | rule the framework owns (a noun without an owner) | `R43-1` |
| F2 | `RenderEngine` is documented as a pure scheduler but its header also carries the session facade, diagnostics, counters, surface driving and threading answers: 1433 lines, 60 signatures, 25 includers. | P1 | `RenderEngine.hpp:205-233` states "pure scheduler" and then four more roles; `measure_graphics_claims.py` counts. | `G3` / `G5` / `G12`; UE separates `FEngineLoop`, `FRenderer`, `FScene`; Filament separates `Engine`, `Renderer`, `View` | readability tax, not a behaviour defect (no consumer asks for a split yet) | `R43-2` |
| F3 | A command answer is a `bool` in one family and a value carrying its reason in every other family, so "did it work, and why not" needs two APIs. | P1 | `PassChain.hpp:109,125,145,264,335,418,476,511,561` all return `bool`; `RenderEngine.hpp:81` is `FrameCallOutcome`, `Plan.hpp:84` is a plan outcome, `Readback.hpp` answers `ReadbackResult<T>`; script counts 167 `bool` returns. | `G4` / `G6`; wgpu validation scopes and `ReadbackResult<T>` in this repo already show the value shape | rule the framework owns (one answer vocabulary, applied to only half the verbs) | `R43-3` |
| F4 | `Frame*` names three different kinds of thing in one namespace: values, mechanisms and measurements. | P2 | `graphics-frame-pipeline.md` 2.11 lists five values; the SDK also exports `FrameGate.hpp` (mechanism), `FrameReport.hpp` (measurement), `FrameTimeline.hpp` (clock) and `FrameCounts`; `src` adds five more mechanism types. | `G1` / `G11` / `G12` | rule the framework owns (a word used at three abstraction levels) | `R43-1` |
| F5 | Scene-change authority is recognised by concrete class, so a custom scene-aware manipulator keeps a stale scene pointer; a failed chain rebind leaves the view stating the new scene while the chain still draws the old one. | P1 | `SceneView.cpp:268-270` tests `dynamic_cast<OrbitCameraManipulator*>` only; `OrbitCameraManipulator.hpp:234,375` owns `scene_`; `SceneView.cpp:230-260` assigns `scene_` first, reports when both rebind attempts fail, and continues. | `G1` / `G4` / `G7`; OSG's update visitor and UE's component registration route the change through the owner | defect of a rule the framework owns (notification by concrete type) | `R43-4` |
| F6 | Leaving a view is an ordered destructor body in the SDK and an ordered `Impl` member block in the host; the order is correct but there is no earlier, callable boundary for a host that must detach before destruction. | P2 | `SceneView.cpp:27-51` drops handlers → leaves surface → drops chain → clears owned rows; `SurfaceWindow.cpp:222-235` documents member order as the teardown order; `graphics-threading.md` 2.20-2.21 states the interval rules but not a single leave sequence. | `G1` / `G7` / `G10`; Filament's `Engine::destroyRenderer` / explicit `close()` peers | gap with a trigger (a host that swaps a view before destroying it) | `R43-4` |

F1 and F4 are one class: concept names that do not correspond to one owner or one level. F3 is the same class
one layer down — an answer value whose shape changes by family. F5 and F6 are the lifetime half: the rules
are correct, but they are expressed as concrete-type branches and destructor order rather than as one seam.

## 4. Design proposals and their argumentation

### 4.1 `R43-1` — Make the vocabulary a contract instead of adding a `Session` type (F1, F4)

**Proposal.** Keep the four-layer model. Add one vocabulary table to `graphics-architecture.md` 2.2 that says,
in one sentence, that "session" is a SCOPE WORD, not a noun, and names its concrete owners: one
`RenderEngine`, the `RenderDevice` it borrows, the frame driver it drives, and the caches/arenas behind that
driver. Make `graphics-frame-pipeline.md` 2.11 carry the `Frame*` table split into three columns — value,
mechanism, measurement — and require a new `Frame*` name to be placed in one column when it is introduced.

**Why this shape.** The fact is not missing: it is spread across objects that already have owners. Adding a
`RenderSession` type would create a fifth frame-layer object with no consumer, move state across an ABI, and
give a second answer to "who owns the frame driver" (`G1`). Renaming every `Frame*` type would break 25
includers for a purely lexical gain. A vocabulary contract closes the class at the place where the ambiguity
is produced — prose — and costs one design-page edit.

**Rejected options.** (a) A first-class `RenderSession` owning engine + device + driver: rejected by `G8` —
the first consumer that needs to hand a session around can still do so today with an engine and a device.
(b) Mechanical renaming of `FramePump`/`FrameReport`/`FrameCounts`: rejected because internal mechanisms are
already in `detail` or have precise names; the defect is the missing table, not the names.

**Verification.** A reader given only the SDK can answer "what does session mean" from one page. The three
documentation gates pass. A future addition that says "session owns X" without naming a concrete owner is a
review comment citing `G1`, not a new type.

### 4.2 `R43-2` — Split the `RenderEngine` header physically, not the object (F2)

**Proposal.** Keep ONE class and ONE behaviour. Move the read-only answers (`capabilities`, `device`,
`frameReport`, `frameResult`, `frameTable`, diagnostics counts, `plan()`) into a second header that the class
includes and that a host may include alone. The command surface stays in `RenderEngine.hpp`. No signature,
vtable, ownership rule or implementation file moves.

**Why this shape.** The header is long mostly because every public function carries a careful contract; that
is a strength. But `G3` asks whether create → configure → run → read → release can be read in one pass, and a
25-includer header with two roles fails that even when every paragraph is correct. A physical split gives a
new reader the command surface first and the read model second, with zero ABI cost and no new abstraction.

**Rejected options.** (a) Split into `FrameCompiler`, `SessionFacade`, `DiagnosticsRoute` objects: rejected by
`G8` — no consumer wants two of them, and each split creates a lifetime question the current single owner
answers. (b) Shorten Doxygen comments: rejected; the comments are the contract and the gates check them.

**Verification.** `measure_graphics_claims.py` reports a shorter `RenderEngine.hpp` and the second header;
`check_header_symbols.py` and `check_doc_symbols.py` still pass; every existing test compiles unchanged. The
mutation that proves the split is a host that includes only the read header and answers a query.

### 4.3 `R43-3` — One answer shape for commands (F3)

**Proposal.** Define one outcome value for public mutating commands: status (`Applied` / `Refused` / `Busy`)
plus a stable code and text, in the shape the repo already uses for `FrameCallOutcome` and
`ReadbackResult<T>`. Apply it first to `PassChain` — `addPass`, `apply`, `restate`, `rebindContent`,
`setPassEnabled`, `restyle`, `commit` — because these are the commands whose refusal a host must currently
read from a diagnostic route after seeing `false`. Keep `bool` for predicates: `isValid`, `canExpress`,
`hasSurface`, `draws`. This is a public-signature batch and must wait for its trigger.

**Why this shape.** `G4` requires a return value to mean what it says. Today `false` says both "not applied"
and nothing about why, while the repo already has the better shape elsewhere — so this is consistency, not a
new abstraction. Modern APIs converge on typed status or error values for validation-heavy verbs; the local
precedent is enough.

**Rejected options.** (a) A repo-wide sweep of all 167 `bool` returns: rejected by `G10` — most are cheap
predicates, and changing them would be churn with no new answer. (b) Throw on refusal: rejected; the engine's
between-frames refusals are expected states, not exceptions. (c) Keep `bool` and add one more out-parameter:
rejected by `G4` — that is the shape `Readback` deliberately deleted.

**Verification.** One `ChainOutcome` case per refusal (`Busy`, invalid plan, foreign owner), each mutation
red; `check_api_style.py` gains a rule that flags a public `bool` verb whose name starts with a command word
unless it is in the predicate table. No test may have to read diagnostics to explain a `false`.

### 4.4 `R43-4` — One scene-change seam and one explicit leave verb (F5, F6)

**Proposal.** Two changes, one seam:

1. Add a small `SceneAware` interface with `setScene(raw_ptr<Scene>)`. `OrbitCameraManipulator` implements it.
   `SceneView::setScene` asks for it with `obj_cast<SceneAware>` — the repo's existing metatype mechanism
   (`graphics-scene.md` 2.10) — instead of `dynamic_cast<OrbitCameraManipulator*>`. A custom manipulator opts
   in by implementing the interface.
2. Move the body of `~SceneView` (handlers → surface → chain → owned rows) into `SceneView::close()`; the
   destructor calls `close()` once. `setScene` commits `scene_` only after `rebindContent` succeeds; on double
   failure it keeps the previous scene and reports, so the view and its chain name one picture.

**Why this shape.** The current rule is "the built-in orbit is special", which cannot be discovered by a host
writing a third-party manipulator. An opt-in interface keeps the vtable of all other manipulators unchanged
and reuses `obj_cast`, whose cost and contract are already measured and stated. Making `close()` explicit does
not change teardown semantics; it gives the host the same sequence at a point where every participant is
still whole, which is the callback-lifetime rule in `copilot-instructions.md`.

**Rejected options.** (a) Put `raw_ptr<Scene>` on `CameraManipulator` itself: rejected — it makes every
manipulator scene-aware and changes a public class layout without a consumer. (b) Make `SceneView` own the
engine: rejected by `G2` — the engine is borrowed on purpose so several views can share it. (c) Roll back by
re-binding to the old scene after failure: rejected — the old chain may already hold the new scene by then;
not committing the new scene is the simpler invariant.

**Verification.** A test manipulator implementing `SceneAware` must receive `setScene` on a swap; an orbit case
stays green. A failed-rebind case asserts that `view.scene()` and `chain.draws(scene)` still agree. A teardown
case registers a step that fails if called after `close()` and destroys the view, following
`SceneViewViewportTest.ALayoutStepNeverRunsWhileTheViewIsTornDown`. Each guard is mutation-verified.

## 5. What is not a defect

- **The scene has no update traversal.** That is `graphics-scene.md` 2.4 and backlog T6, with a real trigger.
  It is a boundary choice (authoring data vs runtime work), not a missing tick; no new item is added.
- **`RenderBackend` is one aggregate for device factory and executor.** This is backlog T32 with an explicit
  trigger. It is honest structural debt, already owned; F2 above does not re-report it.
- **`RenderEngine.hpp`'s length.** Most of it is Doxygen. The finding is the missing command/read split, not
  the byte count.
- **No render graph, no ECS, no virtualized `DrawKind::Custom`.** Each was considered and rejected in
  `graphics-frame-pipeline.md` 2.12 / `graphics-scene.md` 2.14 with `G8`; this review keeps those decisions.

## 6. Batch plan

| Batch | Contents | Why this order | Done when |
|---|---|---|---|
| `R43-1` | F1, F4 | Pure documentation, no ABI; closes the class of "noun without owner" that makes the other findings harder to read | the two vocabulary tables exist; three documentation gates green |
| `R43-2` | F2 | Physical header split with zero behaviour change, while the header is small enough to check by eye | read-only answers are reachable from the second header alone; all existing tests compile |
| `R43-3` | F3 | A public answer-shape batch; needs its trigger and a migration note for hosts reading `bool` | `PassChain` commands answer one value; the `bool`-verb gate reddens on a mutation |
| `R43-4` | F5, F6 | One scene/lifetime seam; the only batch with new tests and a public interface addition | scene-aware custom manipulator case, failed-rebind case and teardown case all pass, each mutation-verified |

Migration and rollback: `R43-1`/`R43-2` touch no signature and roll back by reverting one page or one header
split. `R43-3` is an ABI-visible change to `PassChain` only; its rollback boundary is that header and the one
gate rule. `R43-4` adds an interface and a verb without removing an existing one; the rollback is the
metatype registration and `SceneView::close()` body.

## 7. References

- Code: `src/viz/graphics/sdk/vine/graphics/{RenderEngine,SceneView,PassChain,RenderDevice,FrameReport,FrameGate,OrbitCameraManipulator}.hpp`;
  `src/viz/graphics/src/{SceneView,RenderEngine,ScenePublisher,SessionShape}.cpp`;
  `src/fw/appfw/src/gui/SurfaceWindow.cpp`.
- Design: `graphics-frame-pipeline.md` 2.1-2.12; `graphics-scene.md` 2.4, 2.10, 2.13;
  `graphics-threading.md` 2.19-2.21; `graphics-content-lifecycle.md` 2.9-2.10;
  `graphics-architecture.md` 2.2.
- Records: `../research/graphics-2026-12-02-review-41.md`, `../research/graphics-2026-12-03-review-42.md`,
  `../backlog/graphics.md` (`T6`, `T32`, and the new `T96`-`T99`).
- Rules: `../../.github/copilot-instructions.md` (`G1`, `G3`, `G4`, `G5`, `G6`, `G7`, `G8`, `G10`, `G11`,
  `G12`; Ownership Vocabulary; Callback Lifetime) and the repository's "Fixing a Finding" rule.
