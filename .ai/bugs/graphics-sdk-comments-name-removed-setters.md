# Bug: SDK comments name setters and an accessor the property spelling replaced, and one states the old scheduler

- **Status**: Fixed (2026-12-03, review 41 V9 / batch `R41-3`)
- **Found**: 2026-12-02
- **Module**: `src/viz/graphics` (SDK headers)
- **Files**: `sdk/vine/graphics/RenderPass.hpp`, `FrameDescription.hpp`, `StateResolution.hpp`,
  `PolygonMode.hpp`, `ShadingMode.hpp`, `PassDesc.hpp`, `BuiltinPipeline.hpp`, `RenderEngine.hpp`

## Symptom and impact

A reader following a header's contract finds a method that does not exist:

- `PassDesc.hpp` and `RenderPass.hpp` name `RenderPass::setDesc` ("the node IS a PassDesc", a descriptor
  "adopted as-is"); there is no `setDesc`: a plan's row is adopted through `RenderEngine::applyPlan`, and
  `RenderPass::descriptor()` is the read side;
- `RenderPass.hpp` says `depthView()` returns "the view stated by `setDepthView`" - the value is stated
  through `PassDesc::depth_view`, and there is no `setDepthView`;
- `FrameDescription.hpp` and `StateResolution.hpp` name `RenderPass::setProgramOverride`; the getter is
  `programOverride()` and the value comes from `PassDesc::program_override`;
- `PolygonMode.hpp` and `ShadingMode.hpp` name `RenderPass::setPolygonModeOverride`; the getter is
  `polygonModeOverride()` and the value comes from `PassDesc::polygon_mode`;
- `PassDesc.hpp` and `BuiltinPipeline.hpp` say `RenderEngine` answers `presented_snapshot`; the public
  surface answers `frameResult().query.snapshot` (and `presentedCamera()` for the camera half);
- `RenderEngine.hpp` says each frame "runs the registered passes in ascending order"; since the pass
  graph landed, `PassScheduler` orders dependencies first and uses the announced order only as the
  tie-break.

None of these is a missing capability: the getters exist and the declaration is the setter. The cost is
that the one place the repository says contracts live names members a host cannot call, and a reader
cannot tell a stale pointer from a typo.

## Root cause

The fluent property spelling replaced the `setX` setters in the API and the comments that named them were
not swept. No gate reads a `Class::member` reference in an SDK header, so the drift has no detector - the
same class of stale pointer `check_cross_refs.py` catches for `name.md §N.M`.

## Suggested fix

Correct the six sentences to name the value (`RenderEngine::applyPlan` / `descriptor()`, `PassDesc::depth_view`,
`program_override`, `polygon_mode`, `frameResult().query.snapshot`) and the scheduler rule. Extend
`check_doc_symbols.py` (or
`check_api_style.py`) to resolve every `Class::member` a public header names against the declarations in
the SDK: a name that does not resolve is a failure, with the same `<!-- drift-ok -->` escape hatch the
other gates use. The gate is the cause fix; the sentence edits are the sweep.

## Verification plan

- A header comment naming `RenderPass::setDepthView` fails the extended gate; naming `PassDesc::depth_view`
  passes. Both directions are asserted in the gate's own fixture (the scripts' tests or a `--self-test`).
- The existing gates stay green (`check_doc_symbols.py`, `check_cross_refs.py`, `check_public_docs.py`).

## Fix (2026-12-03)

The cause fix is `scripts/check_header_symbols.py` (ctest `check_header_symbols`): it parses every public
SDK header (`src/**/sdk/**/*.hpp`, 480 files) into a symbol table - classes / structs / unions with their
fields, methods, nested types and bases, plus enum enumerators - and resolves every `Class::member` a
comment names. A class the SDK does not declare is skipped (Qt, a namespace, another engine's type); a
class it declares must have the member, inherited members included. A line carrying `drift-ok` is exempt.
`--self-test` asserts both directions (a missing member fails; declared, inherited, enumerator and foreign
references pass).

Red-first on the pre-sweep tree: **51 findings** in the 480 headers - the six sentences in the record, the
second `setLayerMask` site (`Node.hpp`), `setViewport`, `setOutputName`, `setClearEnabled`,
`RenderEngine::clearPasses` / `removePass` / `hasWindowPass` / `resize` / `buildFrameValue`,
`FrameTable::PassRow`, `Pass::description`, `DrawPacket::opacity`, `ImageSource::ProducedImage`,
`Features::MemoryUsage`, `Capabilities::Limits`, and the appfw examples (`MessageBox::Icon` / `Button`,
`AppConfig::persist_config` / `load_plugins`, `Application::quit`, `ConsoleProgressReporter`'s `Options`).
Every sentence now names the value that exists (`RenderPass::declaration`, `PassDesc::depth_view` /
`program_override` / `polygon_mode` / `layer_mask` / `viewport` / `output`, `frameResult()`,
`compileFrame`, `PassRow`, `draw`, `DrawItem::opacity`, `Features::Feature::MemoryUsage`, ...). Eight
lines in the ABI revision lists name removed members ON PURPOSE ("4u: `Application::init()` was folded");
they carry the `drift-ok` marker instead of being rewritten into history that never happened.

The same stale pointers lived outside the gate's surface and were swept by hand: `SessionShape.cpp` /
`RenderPass.cpp` / `BuiltinPipeline.cpp` / `PublicationStore.hpp` comments, and the two living guides,
which taught `RenderPass::setDepthView` and `RenderPass::setPolygonModeOverride`. The guides are now covered:
`check_doc_symbols.py` rule 4 applies the SAME resolver to `docs/guides/graphics.md` and
`graphics-backends.md` (red-first: appending a sentence naming `RenderPass::setDepthView` fails it; the one
foreign name in a comparison table, another engine's `RenderPass::Command`, carries `<!-- drift-ok -->`).

## Design constraints

Touches **G4** (a contract that names a member must name one that exists) and **G12** (the header is where
the design intent is read).
