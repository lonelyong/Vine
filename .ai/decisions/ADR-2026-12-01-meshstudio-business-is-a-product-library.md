# ADR-2026-12-01: Mesh Studio's business is a product library, and its commands stay entry points

- Status: accepted
- Date: 2026-12-01
- Related: `../design/meshstudio.md` (2.7, 4.1, 9.2), `../design/app-vntest-cli.md` (1.3, F5),
  `../design/appfw-app-hosts.md` (product plugin domain), `../backlog/meshstudio.md` (M1, M2, M3)

> **Superseded in part** by `ADR-2026-12-04-meshstudio-algorithms-are-a-library.md`: the library now holds the
> algorithms only, and `ModelDocument` is the plugin's own header. The command, no-parser and `M3` decisions below
> still stand.

## Background

Two questions arrived together, and only one of them is still open.

**"Should the console front end parse argv into an action and hand it to a handler?"** This is already
answered, and the answer is the command registry: the first non-option token is the command name,
`CommandManager` validates it against the command's own declaration and dispatches it, and the host maps the
outcome to a process exit code (`app-vntest-cli.md` 1.3: "No new command hierarchy or a second argument
parser"; `CliInvocation` / `CliIntent` / `CliExitCode` in `appfw/cli/CliOptions.hpp`). One parser serves four
readers - text dispatch, the generated usage, the GUI's parameter prompts and the console completer - because
the grammar is the declaration, not the tokenizer.

What is missing is a different level, and it is worth stating precisely because it decided this ADR's scope.
The framework has one registered unit, `Command` ("one user operation", `Command.hpp`), and the two levels that
exist in practice are distinguished by **what the execution acts on**:

- a document operation (`simplify`, `generate_normals`, `export`) - target = the open document;
- a file flow (`convert`) - target = none; the body composes the operation layer.

A flow cannot compose the *commands* today: `executeChild` has three shapes and none of them takes a target,
so a child inherits the parent's (empty) target. That is why `convert` calls `ops::` functions directly, and
why it gets no per-step history entry, progress or cancellation point. This ADR does not fix that; it records
that the fix is a dispatch capability with its own consumer, tracked as `../backlog/meshstudio.md` M3.

**"Should the business be an API (classes), with the command only an entry point that calls it?"** This is the
open decision, and the question that makes it re-litigable is *where the API lives*, not whether there is one.

Today the business lives in `plugins/meshstudio/src/ops/MeshOperations.hpp`: free functions plus POD option
structs, header-only, inside the product's **content plugin**. That was a deliberate first shape - the plugin
is loaded by both front ends, and a header-only layer lets the product's test suite drive the same code without
`dlopen`. Three costs have since become visible:

1. A plugin is a `MODULE` (`vn_add_plugin`), so nothing else can link it. `meshstudio-cli`, the GUI and any
   future product reach `simplify()` only through plugin registration; there is no API to call.
2. `test_meshstudio` compiles the header a second time (`target_include_directories` points into the plugin's
   `src/`, and its CMakeLists says so), so one algorithm exists as two images with no ABI between them.
3. Domain policy (what `ratio` means, why clustering and not edge collapse) sits in an extension point. A
   plugin is where third parties add behaviour; the product's own domain is not an extension of itself
   (`G12`).

The framework already anticipates the target shape: `cmake/VinePluginHelper.cmake` names "a product library
installed into `lib/`" and reads `VN_HOST_SHIPPED` to decide that the host ships it, and
`tests/test_cli/product_plugin` uses that property to pin a product root's `RUNPATH` into `lib/` (T32).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep the business header-only inside the plugin | No build change; the suite includes the same header | `G5`/`G12`: the domain is reachable only through a loadable module; `G10`: two compiled copies and no ABI; `G9`: a second front end or product cannot call one function; the plugin owns policy that is not an extension point |
| B. **Product library under the product root** (`src/apps/meshstudio/core`, family `vn::`), commands and the plugin stay thin | One compiled copy, linkable by both front ends, the plugin and the suites; the edge points one way (`core` -> `vn::{Models, MeshIO, Appfw}`) (`G2`); the domain is a module, not a hidden extension (`G12`) | A CMake shape and an install rule; `vn_add_library` cannot be used as-is (it installs SDK headers into the framework's `include/` and appends the target to `VN_SDK_EXPORTED_TARGETS`), so the root states the target by hand until a second product library exists |
| C. A framework module in `src/<layer>` | Every product could reuse it | `G8`: no consumer outside this product today, and product policy (what a ratio means, which simplification) would become a framework fact; the move is mechanical later |
| D. A facade class (`MeshStudio`) owning model, options and results | One entry point per code path | `G7`/`G8`: nothing to own beyond what `ModelDocument` already owns; a class invented for tidiness makes every caller learn a layer that only forwards |
| E. A third-party CLI parser as the product's grammar (`tp::argparse`) | Familiar option syntax, `--help` per command for free | `G1`/`G5`: the declaration already drives four readers and the canonical record; a second parser covers one of them and leaves two grammars. It also contradicts `app-vntest-cli.md` 1.3. `tp::argparse` has no consumer in the tree today |
| F. `executeChild(name, args, target)` now, so `convert` composes commands | The flow reuses every step's declaration, history, progress and cancellation | Changes the dispatch rule: availability must be judged against the target the parent hands over, which is a public API decision with its own consumer (`M3`); doing it in the same batch would put a framework change under a product refactor |

## Decision

- **The business is a product library.** Free functions with POD options (an operation has no state worth
  wrapping), plus `ModelDocument` - the one type that does own state - moving with them. The library is not a
  framework module: it lives under the product root, ships into `lib/`, and is marked `VN_HOST_SHIPPED` so a
  plugin does not get a private copy of it.
- **A command is an entry point, and stays that way.** It keeps the declaration (name, parameters,
  requirements), the history/cancellation identity and the GUI/Ribbon binding; its body calls the library.
  An "action" layer above `Command` is not introduced: the two levels are already distinguished by what the
  execution acts on, and a second table would duplicate dispatch, validation, help, prompts and exit codes
  (`G1`).
- **No third-party argument parser** on the product or framework path. `tp::argparse` may serve a standalone
  `tools/` utility that boots no `CommandManager`; until such a utility exists the target leaves the build so
  the tree states no dependency it does not use. (The build-removal half was withdrawn on 2026-12-01 - see
  Corrections.)
- **The flow question is separate.** `M3` (a flow composed of child commands) is recorded with its trigger and
  is not part of this decision; until it lands, `convert` keeps composing the operation layer, which is the one
  answer to "load, process, write" that exists today.

## Consequences

- Good: one algorithm, one image. The plugin, both front ends and the test suites link the same library, so a
  new operation is one function and one command class (`R8` keeps its meaning) instead of a header compiled
  into every consumer.
- Good: the plugin gets smaller and its remaining content states what it is for - registering the document
  type, the openers, the view, the panels and the ribbon. That is the boundary `G12` asks for: a reader of the
  plugin sees registration, not geometry.
- Good: a second product can call `simplify()` without loading meshstudio's plugin, which is what `G9` is
  about. Promoting the library to `src/<layer>` later is then a move, not a rewrite.
- Bad / cost: the product root states its own `add_library` + `install` + `VN_HOST_SHIPPED`, because
  `vn_add_library` means "framework SDK module" (installs headers into `include/`, joins the export set). The
  helper grows a product mode when a **second** product library exists - not before (`G8`).
- Bad / cost: the library's headers are not installed, so it is an in-tree API with no compatibility promise.
  That is deliberate: nothing outside this repository may depend on it yet, and an installed header would be a
  promise the product has no process to keep.
- Bad / cost: moving `ModelDocument` changes what the plugin and `tests/test_gui` include, and the GUI test
  target currently compiles selected product sources by path (a list that has to be updated with the move).
- Trigger (when to reopen): a second product needs these operations (then promote the library out of the
  product root), a second product library appears (then give `vn_add_library` a product mode), or a caller
  outside this repository asks to link the API (then the headers have to be installed and the compatibility
  question answered).

## Evidence

- `src/apps/meshstudio/plugins/meshstudio/src/ops/MeshOperations.hpp` - the business as it is today: free
  functions, POD option structs, header-only, inside the plugin.
- `tests/test_meshstudio/CMakeLists.txt` - the second compilation, and the comment that says why it exists.
- `cmake/VinePluginHelper.cmake` - `vn_add_plugin` builds a `MODULE`; the "product library installed into
  `lib/`" note and the `VN_HOST_SHIPPED` read in `_vn_deploy_private_files`.
- `cmake/VineLibraryHelper.cmake` - what `vn_add_library` commits to (SDK headers installed, target appended to
  `VN_SDK_EXPORTED_TARGETS`), which is why a product library cannot use it unchanged.
- `tests/test_cli/product_plugin/CMakeLists.txt` - the in-tree precedent for `VN_HOST_SHIPPED`, and
  `vntest_cli_product_plugin` (T32) pins the `RUNPATH` that makes `lib/` reachable from a product root.
- `src/fw/appfw/sdk/vine/appfw/cli/CliOptions.hpp`, `Command.hpp` (`commandUsageText`),
  `CommandManager.cpp` (`validateInvocation`, `promptParameter`) - the one grammar and its four readers.
- `src/fw/appfw/sdk/vine/appfw/Command.hpp` (`executeChild` shapes) - a child cannot be handed a target, which
  is what `M3` is about.
- `third_party/CMakeLists.txt` and `third_party/argparse/CMakeLists.txt` - `tp::argparse` is added and nothing
  links it.
- External practice: MeshLab (`vcglib` library + `meshlab` GUI + `meshlabserver`), Blender (kernel library +
  operator layer + `-b --python`), FreeCAD (`App` without GUI + `Gui`), ParaView (`vtk` + `pvbatch`). All four
  put the domain in a library, keep an operator/command adapter on top, and let the CLI call the same layer.

## Corrections

**2026-12-01 - `tp::argparse` stays in the build.** The last clause of the third decision bullet ("until such a
utility exists the target leaves the build") is withdrawn: the vendored target is kept in `third_party/` as a
dependency the tree holds available, and it is not removed merely for having no consumer today. What survives
is the first half of that bullet - a third-party parser may not become the product's or the framework's
grammar, because the declaration already drives dispatch, the generated usage, the GUI's prompts and the
console completer - and the tree states it by not linking the target: `grep -rn "tp::argparse"` still finds no
consumer, and `third_party/CMakeLists.txt` adds it for a future `tools/` utility rather than for a shipped path.

## Correction (appended 2026-12-27)

The standalone headless path no longer composes processing inside `convert`; `convert()` loads and exports only, while
`simplifyFile()` / `generateNormalsFile()` are separate file actions and a C++ caller composes longer sequences with
`loadModel()` + operations + `exportModel()` (`ADR-2026-12-27-convert-is-format-conversion-not-processing.md`). The
library boundary and the inability of `executeChild` to hand over a target remain unchanged.
