# ADR-2026-12-04: A package names its own targets

- Status: accepted
- Date: 2026-12-04
- Related: `../design/apps-product-template.md` (2.4, 4.2, C4), `../design/meshstudio.md` (2.11, 4.1, 9.3),
  `ADR-2026-12-04-meshstudio-algorithms-are-a-library.md` (its naming and SDK clauses, amended here)

## Background

`vn_add_library()` had two publish modes - a framework module joins `VineTargets`, a library inside a product root
joins `<product>Targets` - and used the framework's `VN_SHARED_LIBRARY_PREFIX` for both. So a product's published
target was `vn::MeshStudioKit`, its file `libvnMeshStudioKit.so`, its headers `include/vine/meshstudio/kit/`, while
its package was `MeshStudio`, its version file `MeshStudioConfigVersion.cmake`, its ABI macro
`VN_MESHSTUDIOKIT_ABI_VERSION` and its directory `lib/cmake/MeshStudio/`.

No decision produced that. The only in-tree justification was `cmake/VineProductHelper.cmake`'s note that the
namespace is "read from the one file that owns it" - an argument against spelling the prefix twice, not an argument
about who owns the name. The cost it left:

- **Two independently versioned packages shared one CMake target namespace.** `find_package(MeshStudio)` and
  `find_package(<third-party product>)` must not both be able to define `vn::Kit`: CMake refuses the second as a
  duplicate imported target, and two organisations cannot coordinate short names. A target namespace is the one
  mechanism that makes that coordination unnecessary.
- **The product already answered "am I a separate SDK?" twice, in opposite directions.** A package with its own
  version file, ABI number and `lib/cmake/<Name>/` directory said yes; `vn::`, `libvn*` and `include/vine/...` said
  "part of Vine". Two answers to one question are the finding (`.github/copilot-instructions.md`, "Fixing a Finding").
- **Adding a product required a global short-name negotiation**, and a collision surfaced as CMake's generic
  duplicate-alias error, with nothing in the tree able to name the rule that was broken.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A **The owner names the namespace**: `meshstudio::Kit`, `libmeshstudioKit.so`, `include/meshstudio/kit/`, C++ `meshstudio::kit`, macro `MESHSTUDIO_KIT_API` | A package's targets live in the package's namespace, so two product packages cannot collide; the spelling states the owner; one derivation (namespace = lower-case package name) drives the alias, the file name, the export macro head and the export NAMESPACE, while the include root and the C++ root follow the module's `sdk/` directory | The product's existing target, file, header path, C++ namespace and macro all move once; every doc and test naming them moves with them |
| B Keep `vn::` for products (the state before this ADR) | No migration | Keeps both costs above; a third-party product SDK must share a namespace with the framework and with every other product |
| C `MeshStudio::Kit` - the package name verbatim, as Qt does (`Qt6::Core`) | Zero derivation; the consumer reads exactly what it passed to `find_package` | The C++ namespace is lower-case in this repository (`vn::`, `vn::models`), so the target and the type it names would be spelled in two cases; and the framework's own pair (`Vine` package, `vn` namespace) would remain the unexplained special case |
| D Derive the namespace from the product **id** instead of the package name | The id already exists in scope | A product whose `PACKAGE` differs from its id would answer `find_package(X)` with `y::Target`; the consumer has two words to learn and nothing checks them |
| E Keep one root and nest the product inside it (`vn::meshstudio::Kit`) | One umbrella, C++ stays as it was | Still one shared target namespace across independent packages - the defect restated one level down |

## Decision

**Option A.**

- **The rule, stated once.** `cmake/VineModuleHelper.cmake` owns the answer to "which namespace does a module's
  target live in": the framework's (`VN_FRAMEWORK_NAMESPACE`, stated at the top level) for a framework module, the
  product's package name lower-cased for a product library. `vn_begin_product(<id> PACKAGE <Name>)` derives
  `VN_PRODUCT_NAMESPACE` from `PACKAGE` and hands it down the way it hands down the id, so `vn_add_library()` and
  `_vn_finish_product_package()` read one variable and cannot disagree about the export namespace.
- **One name, derived renderings - not one variable per use.** The namespace is the real target's head, the library
  file's base prefix, the export macro's head and the export set's NAMESPACE. Those are renderings of one fact, so they
  are derived, never independently settable: a product library's short name does not repeat the product
  (`vn_add_library(... Kit)` gives `meshstudioKit`, `meshstudio::Kit`, `libmeshstudioKit.so`, `MESHSTUDIO_KIT_LIB`),
  and the framework keeps `vnModels`, `vn::Models`, `libvnModels.so`, `VN_MODELS_LIB`. The real target is
  `<owner><ShortName>` - the same string as the file's base name - and `EXPORT_NAME <ShortName>` makes the installed
  IMPORTED target the short public spelling, so a consumer never sees the owner twice. The *include root* is the one
  spelling that is a second fact: it is the `sdk/` directory's name - `vine` for the framework against `vn` for its
  namespace, `meshstudio` for the product - which is why `check_include_hygiene.py` derives it from the tree instead
  of from a variable.
- **The package names its export set and its directory.** `<Package>Targets` is both the CMake export set and the
  installed file (`VineTargets`/`VineTargets.cmake`, `MeshStudioTargets`/`MeshStudioTargets.cmake`), and
  `lib/cmake/<Package>/` is where the config sits with `<Package>Config.cmake` naming the package. The framework and
  the products follow the same rule; only the NAMESPACE inside the file differs per owner.
- **The export macro follows the same head.** `vn_add_library()` defines `<OWNER>_<SHORT>_LIB` (`VN_MODELS_LIB`,
  `MESHSTUDIO_KIT_LIB`) and the module's global header declares `<OWNER>_<SHORT>_API` from it. Two products may both
  own a `Kit` without their macros colliding, which a bare `VN_KIT_API` would allow.
- **The product's own vocabulary moves with it.** Every product's *published* namespace is the owner's root, and so
  is the code in the product root that publishes it: the meshstudio plugin's types are `meshstudio::ModelDocument`,
  not `vn::meshstudio::ModelDocument`. Leaving the product's internals under `vn::` while its SDK is `meshstudio::`
  would recreate the split inside one product.
- **What this does NOT rename.** `plugins/vine/<id>/` stays: it is the framework's *discovery layout* - the host
  scans that root, and a plugin's domain below it is the product id - not an ownership namespace. `vn_plugin_<short>`
  likewise stays a build-tree target prefix (`apps-product-template.md` 2.10): it exists so ninja's output alias
  cannot shadow a plugin target, and its short names are already globally unique because plugin files share one root.
  `src/apps/common` stays `vn::apps` - it is application support the framework ships, and the design already states
  that `common` is not a product.
- **Scope.** The rule is stated for what a *package publishes* and for the product root that publishes it. The test
  harness's sample plugins (`src/apps/vntest/plugins/*`, `tests/**`) publish no package and keep their spelling
  (`vn::demo`); a product that starts publishing follows the rule - `vntest` would become `vntest::` on the day it
  names a `PACKAGE`.
- **No compatibility spelling.** meshstudio has not been released; `dist/` is a local install. The old names are
  deleted rather than aliased, because an alias would keep the duplicate answer alive in the one place a consumer
  reads.

## Consequences

- Good: two product packages can be found in one build without a shared naming authority; `find_package(MeshStudio)`
  yields `meshstudio::Kit`, and the same `meshstudio` root names the headers, the library file and the types.
- Good: the framework's namespace stops meaning "everything built here" and starts meaning "what the framework
  owns" - the property every other ownership question in this tree is already answered by.
- Good: `vn_add_library()`'s two modes now differ in what they publish *and* who they publish it as, and the second
  answer is derived from the first (`VN_PRODUCT_NAMESPACE`), so it cannot drift.
- Good: the real target carries the owner too (`vnModels`, `meshstudioKit`, and the object set
  `<owner><ShortName>Objects`), so two products may each own a `Kit` in one build graph; `<owner>::<ShortName>` stays
  the alias and - through `EXPORT_NAME` - the installed name, so a consumer writes `meshstudio::Kit` before and after
  installation and never sees the owner twice. `vn_add_library()` refuses a real target name that is already taken with
  a message that states the rule, instead of leaving CMake's duplicate-target error to explain it.
- Cost: a one-time rename of one product's target, file, header directory, C++ namespace, export and ABI macros, and
  of every test and document naming them. Not on any per-frame path, and cheaper now than after a release that would
  need a shim.
- Cost: the framework's targets gained their owner as well (`Models` -> `vnModels`), so a build-tree script that
  linked the real name instead of the alias moves to the alias. The real name was never exported nor promised - the
  alias is the supported spelling - and the rename is what makes one rule serve both owners.

## References

- `cmake/VineModuleHelper.cmake` (`VN_FRAMEWORK_NAMESPACE`, the owner-namespace rule)
- `cmake/VineLibraryHelper.cmake` (real target, alias, `EXPORT_NAME`, export macro, install root)
- `cmake/VineProductHelper.cmake` (`VN_PRODUCT_NAMESPACE`, the product package's export `NAMESPACE`)
- `src/apps/meshstudio/kit/CMakeLists.txt` (the worked example)
- `.ai/design/apps-product-template.md` 2.4 and `C4`; `.ai/design/meshstudio.md` 2.11 and 4.1
