# ADR-2026-12-04: The algorithms are a kit; the document belongs to the plugin

- Status: accepted
- Date: 2026-12-04
- Related: `../design/meshstudio.md` (2.11, 4.1, 9.3), `../design/apps-product-template.md` (2.4, 2.9),
  `../design/meshstudio-editing.md` (9.1), `ADR-2026-12-01-meshstudio-business-is-a-product-library.md`
  (superseded in part)

## Background

`ADR-2026-12-01-meshstudio-business-is-a-product-library.md` moved "the operations and `ModelDocument`" out of
the content plugin into one product library, because a plugin is a `MODULE` that no other image can link. That
decision was right about the algorithm and left one library holding two kinds of thing: functions over a
`models::Model`, and a document type that exists only inside this host.

Two facts were not visible when it was written.

- **A caller may have no document at all.** The kit's contract is "give me a `models::Model`": `simplify`,
  `generateNormals`, `deleteTriangles`, `mergeNodes`, `modelBounds`, `loadModel` and `exportModel` name a model and
  a path and nothing else. A tool, a script or a second host has a model, not a `ModelDocument`, and should not
  have to build an `appfw::Application` to simplify a mesh.
- **Only the plugin constructs a document.** `ModelDocument` was included by sixteen files under
  `src/apps/meshstudio/plugins/meshstudio/src` and three under `tests/test_gui`, and every one of them is the
  plugin (or a suite that compiles the plugin's sources). The library itself used the type in no signature. So
  keeping the document there made every consumer of the algorithms link `vn::Appfw` - the whole host framework -
  for a type none of the algorithms touch.

A third observation is about the name. The module holds the product's mesh algorithms; it is not one subsystem
step, not one pipeline stage and not one filter. The repository already spends its render vocabulary on
`Pass` (`RenderPass`, `PassChain`, `PassDesc`, `PassRegistry`; `.ai/memory/glossary.md` defines `pass` as "one
`PassDesc`"), and its UI vocabulary on `Filter` (`Sampler::Filter`, a picker's file filter, a panel's text
filter). A third meaning of either word in one repository is a false friend, not a name.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A **One library of algorithms, shipped as the product's own SDK; the document moves into the plugin** | The algorithms link `vn::Models` + `vn::MeshIO` only, so a suite or a tool proves them usable with no document layer; a third-party plugin compiles against installed headers and links `vn::MeshStudioKit`; the document type sits beside the only code that makes one; the library name says what it holds | The product owes a package, a version and an ABI number (`M19`); its headers land in the same `include/` as the framework's |
| B Keep one library holding both (`vn::MeshStudioCore` as it was) | No change | Every algorithm consumer links `vn::Appfw` for a type that appears in no algorithm signature; the library's promise ("algorithms on a model") is contradicted by its link line; a caller with no host is refused by the build, not by the design |
| C Two libraries: algorithms, and document support | Each half states its own dependencies | Two images where one suffices, and the document half would have exactly the plugin as its consumer - a library with one in-process consumer is a directory with an install rule (`G8`) |
| D Header-only algorithms | Nothing to link | The failure the 2026-12-01 ADR already rejected: one image per consumer, one compilation of the same code per suite, and no ABI where the plugin imports it |
| E Keep the algorithms in the plugin | Fewest images | A `MODULE` cannot be linked, so only a second `dlopen`-driven test could run an algorithm (2026-12-01, rejected there) |
| F A framework module (`src/loaders/meshops`, `vn_add_library`) | The framework's package, export set, version and ABI come for free | It moves the algorithms out of the product that motivates them, renames the namespace away from `meshstudio`, and publishes a product's algorithm as a framework module; the owner of that capability is the framework, which has no second consumer today - deferred, not rejected (the trigger is in the last section) |

## Decision

**Option A.**

- **The kit.** Target `vn::MeshStudioKit`, library `MeshStudioKit`, directory `src/apps/meshstudio/kit/`,
  namespace `vn::meshstudio::kit`, installed header spelling `vine/meshstudio/kit/Operations.hpp` (its source lives
  in `kit/sdk/`), export macro `VN_MESHSTUDIOKIT_API` selected by `VN_MESHSTUDIOKIT_LIB`. It links `vn::Models` and
  `vn::MeshIO` publicly (both are named by the header) and `vn::Geom` privately (the bounds walk uses
  `geom::spatial::Aabb`). It links no `vn::Appfw` and no `vn::Graphics`; that absence is the contract, and
  `test_meshstudio` linking it with no `vn::Appfw` on its link line is the test of it.
- **The SDK half.** The headers live in `kit/sdk/vine/meshstudio/kit/`, are installed to
  `<prefix>/include/vine/meshstudio/kit/`, and the target is exported into a package of the product's own
  (`find_package(MeshStudio)`, config and version under `lib/cmake/MeshStudio/`). ONE PACKAGE PER PRODUCT: the root
  names it once (`vn_begin_product(meshstudio PACKAGE MeshStudio)`), every library `vn_add_library` publishes in this
  subtree joins `<product>Targets`, and the package is generated at the end of the product root - so a second library
  arrives in the same package and a consumer never chases the library of the month. `vn_add_library` reads the product
  scope from the directory (`VN_PRODUCT_ID`), so the same function builds every framework module; a library under
  `src/apps/` with no product root is a configure error, and a product library whose root names no `PACKAGE` is one too.
  The package finds `Vine` first, because `vn::Models` and `vn::MeshIO` are the framework's imported targets. It is
  deliberately NOT added to `VineTargets`: that set is the framework's export set, and a product inside it would ship
  a product to every consumer of the framework. `VN_MESHSTUDIOKIT_ABI_VERSION` states the binary contract (signature, struct layout,
  enum width), and the package's version file refuses a mismatched major at configure time.
- **The `sdk/` spelling is the repo's own SDK marker.** `check_public_docs` and `check_header_symbols` read
  `src/**/sdk/**`, so a header placed there is SDK to the gates - the documentation and comment obligations that
  come with installing a header are checked rather than remembered.
- **The document.** `ModelDocument.hpp` lives beside the plugin's sources
  (`plugins/meshstudio/src/ModelDocument.hpp`), is included with quotes by the opener, the panels, the view and the
  commands, and is not a library API at all - a document type is a registration its plugin makes, and nothing
  outside that plugin can register it.
- **The shape of an algorithm.** Unchanged by this decision: a free function over `models::Model` plus an options
  value and an `OperationResult`. `convert` composes them in the documented order. A composable chain object is a
  separate question and gets its own decision; this one does not prejudge it.
  **Superseded in part (2026-12-04)**: the free functions remain the algorithms, and
  `ADR-2026-12-04-meshstudio-operations-are-configured-objects.md` adds the configured form (`Operation`,
  one class per file, `runOperations`) over them. The kit's link line, SDK packaging and ABI owner are unchanged.
- **The name.** `Kit` because the library holds a set of tools for a model rather than one stage of a pipeline.
  `Pass`, `Filter`, `Ops`, `Alg`, `Processing` and `Core` are rejected below.

This supersedes one clause of `ADR-2026-12-01-meshstudio-business-is-a-product-library.md`: that `ModelDocument`
moved with the functions. The rest of that ADR stands - a command keeps the declaration, the history identity and
the ribbon binding; no action layer sits above `Command`; no third-party argument parser; `executeChild(target)` is
backlog `M3`.

## Consequences

- Good: the algorithms can be run by a test, a tool or another host with a `models::Model` and nothing else, and the
  link line states that instead of a comment claiming it; a third-party plugin can call them because they are an
  installed package with a stated ABI, not an in-tree header; the document type is where the only code that
  constructs one lives; a reader who sees `kit::simplify` knows it is an algorithm, not a pipeline stage and not a
  filter.
- Bad / cost: `src/apps/meshstudio/core` disappears from the tree, so every design page that named it is updated in
  the same batch (the `check_ai_docs` gate names each one); three `test_gui` includes change from
  `<vine/meshstudio/ModelDocument.hpp>` to `"ModelDocument.hpp"`; `MeshStudioCore` is installed no longer and the
  stale `libMeshStudioCored.so` in an existing install tree is deleted by hand.
- Bad / cost: a consumer now needs two packages found (`Vine` for `vn::Models` / `vn::MeshIO`, `MeshStudio` for the
  kit), and the ABI number is a promise the product has to keep - it is bumped by a signature change, not by a
  release. The product's headers share `<prefix>/include/` with the framework's; a product remove/rename therefore
  has to clean them.
- Known limitation (not introduced here, surfaced by the `sdk/` move): `check_public_docs`'s parser only nests a
  namespace whose `{` sits on the same line, so namespace-scope free functions in headers that follow the house
  style (`namespace vn::x` then `{`) are not judged. The kit's own header is fully documented; widening the checker
  is its own batch because it would report the same blind spot across `graphics`, `appfw` and `async` at once.
- Bad / cost (honest): `Kit` is a packaging word, not a domain word. `G12` prefers a name that shows the domain;
  no domain noun covers simplify + normals + delete + merge + bounds + conversion without either lying (they are not
  one "pipeline", not one "filter") or colliding with the render vocabulary, so the module's contents are stated in
  the header's own `@brief` and the name stays a container word for them.
- Trigger (when to reopen): a consumer that is not a meshstudio plugin needs the algorithms - a tool, another
  product, a framework module calling them - which is when option F (a framework module under `vn_add_library`)
  becomes the right home instead of a rename; or a chain object is asked for (then the shape of `Step`/`runSteps` is
  designed on its own, with its own rejected options).

## Evidence

- `src/apps/meshstudio/kit/sdk/vine/meshstudio/kit/Operations.hpp` - the algorithms' public contract, whose
  `@brief` states the layering rule (`no document, no command, no view`) and that the headers are the SDK.
- `src/apps/meshstudio/kit/sdk/vine/meshstudio/kit/meshstudiokit_global.hpp` - the export macro and
  `VN_MESHSTUDIOKIT_ABI_VERSION`.
- `cmake/VineProductConfig.cmake.in` - the template of a product's package config (named for what it is: the package's
  own name is the product's choice): `find_dependency(Vine)` first, because the export file names `vn::Models` /
  `vn::MeshIO`, then `<Package>Targets.cmake` and `check_required_components`.
- `src/apps/meshstudio/kit/CMakeLists.txt` - two statements: `vn_add_library(MESHSTUDIOKIT_TARGET_NAME MeshStudioKit)`
  and the link line; the scope, the header install, the export set and the package come from the helper.
- `cmake/VineProductHelper.cmake` - `vn_begin_product(<id> PACKAGE <Name>)` owns the product package: it records the
  name, refuses a duplicate, and finishes the package at the end of the product root (a product with no exported
  library publishes nothing).
- `cmake/VineLibraryHelper.cmake` - one function, two publish modes: the scope comes from the directory, the silent
  direction (under `src/apps/` without `VN_PRODUCT_ID`) is a configure error, and the scope is stated as a target
  property (`VN_HOST_SHIPPED`, `VN_LIBRARY_SCOPE`, `VN_PACKAGE_NAME`). A product library only joins `<product>Targets`.
- `src/apps/meshstudio/plugins/meshstudio/src/ModelDocument.hpp` - the document type in its new home, still
  header-only and still including no kit header.
- Consumers that moved: `MeshFileOpener.hpp`, `ModelRenderView.hpp`, `StructurePanel.hpp`, `ModelInfoPanel.hpp`,
  `MeshStudioPlugin.cpp` and `commands/*.cpp` include `"ModelDocument.hpp"`; each command's `kit::` calls are the
  same functions under the new namespace.
- `tests/test_meshstudio/CMakeLists.txt` - `vn::MeshStudioKit` and no `vn::Appfw`; the suite's include is
  `<vine/meshstudio/kit/Operations.hpp>` only.
- `cmake/VineCompileOptions.cmake` - the one statement of the compile options, shared by every helper.
- `.ai/memory/glossary.md` - `pass` is "one `PassDesc`", which is why the module is not named for a stage.
- **Amended in part (2026-12-04)** - the naming and packaging clauses above record this decision's moment. A product
  package now names its own targets (`ADR-2026-12-04-a-package-names-its-own-targets`): the target is
  `meshstudio::Kit`, the library `libmeshstudioKit.so`, the header root `include/meshstudio/kit/`, the C++ namespace
  `meshstudio::kit`, and the macros are `MESHSTUDIO_KIT_API` (from `MESHSTUDIO_KIT_LIB`) and
  `MESHSTUDIO_KIT_ABI_VERSION`. What the kit holds, what it links, and what it is NOT (`vn::Appfw`, `vn::Graphics`,
  `VineTargets`) are unchanged.
