# ADR-2026-12-04: An operation is a configured object over a kit function

- Status: accepted
- Date: 2026-12-04
- Related: `../design/meshstudio.md` (2.7, 2.8, 3.14, 4.1, 5.1, 9.3),
  `ADR-2026-12-04-meshstudio-algorithms-are-a-library.md` (its "shape of an algorithm" clause)

## Background

`ADR-2026-12-04-meshstudio-algorithms-are-a-library.md` fixed the kit as free functions over
`models::Model` plus an options value and an `OperationResult`, and deliberately left a composable chain
object for a separate decision. Two facts have made that decision due.

- **The kit is a product SDK.** A consumer that is not a meshstudio plugin compiles against the installed
  headers and links `vn::MeshStudioKit`; its code is C++, not a command line. Configuring a step means
  filling an options struct, and composing two steps today means calling two functions and re-reading
  `OperationResult` at each call site.
- **The same sequence is written more than once.** `convert` composes `loadModel`, an optional
  `simplify`, an optional `generateNormals` and `exportModel` by hand, including the stop-on-failure
  checks; a consumer with no document and a consumer inside a tool each write the same loop.

The shape requested was explicit: operations are **instantiated**, some carry **settable parameters**, and
one operation is **one file**. `Step` was considered as the type name and rejected: it names a position in
a process, not a thing this product has, and it would give a fourth meaning to a processing word the
repository already spends on render passes.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A **One abstract `Operation`, one concrete class per in-place algorithm, one file each; the free functions stay** | A C++ consumer configures an object once and applies it to several models; a heterogeneous list is possible; each algorithm keeps its function and its test; the library's shape stays "functions over a model" | Four small classes, four headers and four translation units; the ABI gains one vtable contract |
| B Keep free functions only | Nothing to learn; no new symbols | The configure-once reuse and the ordered run stay a hand-written loop in every consumer; `convert` keeps its own copy of the order |
| C Make one class per algorithm the ONLY API and remove the functions | One way to call an algorithm | Breaks the existing surface for a rename; the function is what the class would call anyway; a stateless wrapper would have to be re-entered for every one-shot use |
| D `std::function<OperationResult(Model&)>` as the step type | No inheritance; lambdas compose | The callable type crosses the installed ABI, which pins an STL type in a product package; a third-party algorithm cannot be a type with its own options |
| E A graph/filter pipeline language | Declarative composition | `../design/meshstudio.md` 1.3 and `D6`: no consumer, and the kit has no frame, no scheduling and no declared inputs/outputs; `G8` / `G7` |

## Decision

**Option A.**

- **The base.** `Operation` is declared in `Operation.hpp`, with `OperationResult`; it states a `name()` and
  a `const apply(models::Model&)`. It owns no model, no document and no per-run state, so an instance may be
  applied to several models. Copy and move are deleted: an operation is configured where it is built and
  used through a reference or an owning pointer, so a copy through the base type cannot slice it.
- **The built-ins, one per file.** `SimplifyOperation`, `GenerateNormalsOperation`,
  `DeleteTrianglesOperation` and `MergeOperation`, each declared in its own header of the same name and
  defined in its own translation unit under `kit/src/`. Each holds its options value (and, for the two that
  take references, a COPY of them), exposes Qt-style accessors (`ratio()` / `setRatio()`), and its
  `apply()` calls the free function. The free functions remain the algorithms and the non-polymorphic entry
  point; an operation is a binding, not a second implementation (`G1`).
- **The runner.** `runOperations(Model&, span<const Operation* const>)` applies the list in order and stops
  at the first `ok == false` or `implemented == false`; the message is `"<name>: <reason>"`, `changed` is
  the logical or of the steps that ran, an empty list is an unchanged success, and a null pointer is
  refused. It does not broadcast: the caller that owns a document announces the summed change once.
- **What is not an operation.** `modelBounds` is a read-only query; `smoothNormals` is a per-`Mesh` helper;
  `loadModel` / `exportModel` / `convert` are I/O. A class for any of them would have to pretend a query is
  a change or a file is a model, so the base's contract is "transform a model in place".
- **`convert` composes the runner.** Its two optional steps are built as operations and run through
  `runOperations`, so the fixed order (simplify, then normals) has one implementation.
- **ABI.** New classes and functions are additive symbols, so `VN_MESHSTUDIOKIT_ABI_VERSION` does not move
  for them. `Operation`'s vtable IS a contract, because a consumer may derive from it: a virtual added to
  the class goes at the END, and any change to the existing order bumps the number.

## Consequences

- Good: a consumer with no command layer composes a sequence in one call, and the failure it gets names the
  step; `convert` no longer restates the order or the stop policy; a third-party algorithm implements the
  same interface the built-ins do, so the SDK is not a closed catalogue (`G9`).
- Good: the free functions stay, so the plugin's commands, the opener and every existing test keep calling
  the algorithm directly, and a one-shot use needs no object (`G8` is satisfied in the other direction:
  nothing was removed to make room).
- Bad / cost: the same algorithm can be reached two ways (function and object). The line is stated in the
  header and the design page: the function is the algorithm, the object is the algorithm with its options
  bound; a caller that has no reason to reuse a configuration calls the function.
- Bad / cost: `MergeOperation::apply()` cannot report the merged node's index (`MergeResult::node`), because
  the base returns only `OperationResult`. A caller that selects the merged node calls `mergeNodes()`.
- Bad / cost: `DeleteTrianglesOperation` and `MergeOperation` copy their reference sets, so configuring one
  from a large selection allocates once. That is a configuration cost paid once, not a per-frame cost, and
  it is what lets the caller drop the view's selection after configuring the operation (`G10` / `G14`).
- Trigger (when to reopen): a consumer needs progress or cancellation inside a step (then the borrowed
  `OperationContext` seam is designed, and it must not become a second `appfw::ProgressHost`); or the
  built-in set grows enough that the per-file rule needs a subdirectory.

## Evidence

- `src/apps/meshstudio/kit/sdk/vine/meshstudio/kit/Operation.hpp` - the base and `OperationResult`.
- `.../SimplifyOperation.hpp`, `.../GenerateNormalsOperation.hpp`, `.../DeleteTrianglesOperation.hpp`,
  `.../MergeOperation.hpp` - one operation per header.
- `src/apps/meshstudio/kit/src/*Operation.cpp` and `RunOperations.cpp` - the bindings and the runner.
- `src/apps/meshstudio/kit/src/Convert.cpp` - the batch composition is `runOperations`.
- `tests/test_meshstudio/MeshOperationsTest.cpp` - an operation equals its function, a delete keeps the
  copied references after the caller drops them, the chain applies in order, stops at the first refusal
  and names it, and an empty list is an unchanged success.
- `.ai/memory/glossary.md` - `pass` is one `PassDesc`, which is why neither `Pass` nor `Pipeline` is reused
  here.
- **Amended in part (2026-12-04)** - the namespace, target and macro spellings above are now `meshstudio::kit`,
  `meshstudio::Kit` and `MESHSTUDIO_KIT_ABI_VERSION`: a product package names its own targets
  (`ADR-2026-12-04-a-package-names-its-own-targets`). The operation classes, `runOperations` and the ABI rule are
  unchanged.

## Correction (appended 2026-12-27)

`OperationResult::implemented` was removed from the SDK and `runOperations()` now stops only on `ok == false`;
`NormalsOptions` was renamed `GenerateNormalsOptions` and cancellation is atomic for every built-in operation
(`ADR-2026-12-27-meshstudio-operation-contracts-are-strict.md`). The configured-operation and free-function split is unchanged.

## Correction (appended 2026-12-27)

`convert` no longer composes optional operations through `runOperations()`; it is format/encoding conversion only.
`simplifyFile()` and `generateNormalsFile()` are the standalone one-operation file helpers, and `runOperations()`
remains the composition primitive for callers that need a longer sequence
(`ADR-2026-12-27-convert-is-format-conversion-not-processing.md`). The configured-operation/free-function split
stands.
