# Command capability declarations

> **Status**: draft
> **Last verified**: 2026-12-01
> **Scope**: a proposal for a listable, target-owned mirror of document and view abilities in command availability. It does not replace capability interfaces or dynamic command availability.
> **Sources**: `Command.hpp`, `CommandManager.hpp`, `CommandManager.cpp`, `CommandBinding.cpp`, `CliApplication.cpp`, `CliOutput.hpp`, `CliOutput.cpp`, `CommandTarget.hpp`, `DocumentView.hpp`, `View3D.hpp`, `ShadingModeCommands.cpp`, `AppShellDisplayTest.cpp`, `appfw-app-hosts.md`, `appfw-command-binding.md`, `appfw-command-manager.md`, `app-vntest-cli.md`, `ADR-2026-11-29-view-abilities-are-interfaces.md`, `ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md`.
> **Backlog**: `../backlog/appfw-cli.md` T12

This is a research proposal, not the current contract. No public API or runtime behaviour changes until the design is accepted.

## 1. Overview

### 1.1 Problem and Background

The accepted design makes a target's ability an interface implemented by the target. A command casts the resolved document or view to that interface; the cast is the runtime answer. This avoids a framework-owned ability taxonomy and keeps identity (`document_types`) distinct from behaviour (`G1`, `G9`).

The cost is explicit in `ADR-2026-11-29-view-abilities-are-interfaces.md`: an ability cannot be listed or declared-unavailable before dispatch. Dynamic `Command::availability()` now lets a binding ask a command instance and grey out the item, but `--list-commands` deliberately uses cached declared metadata and never constructs every registered command. T12 is the remaining request for a listable declaration.

The current CLI listing context contains the current document but no view (`CliApplication.cpp`, `ListCommands`). A console host therefore cannot evaluate whether a view provides an ability. It can report the required view capability, while its availability answer remains `NeedsView`.

The nearest in-tree example is `app_shell`'s five `set_shading_*` commands. Their buttons stay enabled on a plain view because those command classes do not currently override `availability()`. This is not yet evidence for a framework-wide static ID channel: the binding can already ask dynamic availability for one item, so a command-local override can grey these buttons while preserving the interface as the authority. T12 is justified only by a target-aware bulk listing that cannot afford to instantiate each command.

There is a second limitation in the existing metadata pipeline: registration obtains `CommandRequirements` by constructing one command instance. If that factory throws or returns null, registration still succeeds with empty listing metadata (`CommandManager.cpp`, `listingMetadata`). A capability field added to `CommandRequirements` inherits this limitation. A listing must not misrepresent missing metadata as an empty requirement set.

### 1.2 Goals

- Decide whether T12 has a current consumer after dynamic command availability landed.
- State the smallest observable trigger that would justify a static, listable capability mirror.
- Preserve a candidate shape for that trigger without treating it as an approved API.

### 1.3 Non-goals

- Do not replace capability interfaces with stringly typed dispatch or authorization.
- Do not make capability IDs describe transient state such as selection, edit mode, device readiness or active backend state.
- Do not add a closed enum, a string condition language, document categories (T13), or a plugin-level capability gate.
- Do not claim that a headless CLI can inspect a view it does not own.

### 1.4 One-paragraph Conclusion

Do not add a declared capability-ID channel now. `CommandBinding` already asks each command instance's dynamic `availability()` before enabling an item, and the only in-tree target-ability command family (`set_shading_*`) is GUI-only. The CLI listing has no view target, so it cannot use a view capability declaration to answer whether the current view supports the operation. Adding IDs now would duplicate the interface contract and require an ABI migration without a current consumer (`G1`, `G8`). Keep T12 trigger-gated. Reopen only when a target-aware bulk command catalog must filter a command set by structural document/view ability without constructing each command; profiling that consumer establishes whether the avoided construction cost pays for the mirror.

### 1.5 Decision in One Sentence

Retain target interfaces as the structural and execution authority, keep `Command::availability()` as the pre-click dynamic answer, and defer capability IDs until a target-aware bulk-listing consumer or measured construction cost makes the mirror worthwhile.

## 2. Design Points

The following is a conditional candidate, not a recommendation to implement now. It records the smallest plausible shape if the reopen trigger in §1.4 occurs; every point is subject to that consumer and to resolving the metadata-source gap in §6.4.

### 2.1 Capability IDs are an open, scoped mirror (G1, G4, G9)

- **What**: add `document_capabilities` and `view_capabilities` to `CommandRequirements`. Each is a set of required, case-sensitive, namespaced string IDs. Every listed ID is required; an empty set means no requirement. A non-empty document set implies `needs_document`, and a non-empty view set implies `needs_view`, just as `document_types` implies `needs_document`.
- **Why**: the target has two different owners and lifetimes. Separate fields prevent a document ability and a presentation ability from becoming one untyped context-id bag. Open strings allow independently shipped plugins to add abilities without editing a central enum.
- **Boundary**: the module that owns an ability defines its canonical ID constant in its SDK header. IDs name stable structural contracts, not implementations or current readiness.

### 2.2 The target publishes its own declared IDs (G1, G5, G10)

- **What**: add an optional `CommandCapabilityProvider` SDK interface with `hasCommandCapability(const String& id) const`. A document or view may implement it; an object without it answers false. The document provider is queried only for document IDs, and the view provider only for view IDs.
- **Why**: `CommandAvailabilityContext` already carries the resolved document and opaque view references. A direct membership query avoids exporting a borrowed collection and its lifetime contract, and avoids a global registry or a second registration path.
- **Boundary**: this answers stable structural support only; it must not inspect selection, mode, backend readiness or other mutable state. The query is read-only, allocation-free and safe under the target's documented access model. Dynamic state uses `availabilityChanged` and `Command::availability()`.

### 2.2.1 The ID mapping is an explicit, testable mirror (G1, G11)

- **What**: the interface owner defines one canonical ID constant beside the interface. A target that implements the interface also answers true for that ID. A consumer requiring the ability uses the same constant in `CommandRequirements`.
- **Why**: standard C++ has no reflection that can enumerate a class's arbitrary interface bases. A listable string ID cannot be derived automatically from `dynamic_cast`; the provider-to-interface mapping is therefore real duplication, not an abstraction that removes it.
- **Boundary**: use the canonical form `<owner>/<ability>`: two non-empty ASCII components, lowercase letters / digits / `.` / `_` / `-`, with exactly one `/`; comparison is byte-exact. This trades a second declared fact (`G1`) for pre-dispatch filtering and machine-readable listings (`G4`, `G11`). Each ID is added with a test that asserts both the provider answer and the corresponding interface cast. The cast and operation remain the runtime authority.

### 2.3 The declared evaluator remains the only static rule (G2, G6, G11)

- **What**: extend `CommandRequirements::evaluate()` to test required IDs against the corresponding target provider, with all-of semantics. Keep deterministic order: document presence, document type, document capabilities, view presence, view capabilities, host capability, interactive input. Append `MissingDocumentCapability` and `MissingViewCapability` to `CommandAvailabilityReason`; the detail names the first missing ID in requirement declaration order.
- **Why**: dispatch, the binding and the CLI already share one evaluator and one reason/detail result. A new check belongs there rather than in a second UI-specific filter.
- **Boundary**: missing target presence wins before capability lookup. An unknown required ID does not match and yields the corresponding missing-capability reason; no registry lookup or plugin load is needed. The registration metadata validator rejects empty, malformed or duplicate required IDs before caching the command.
- **Lock rule**: evaluating requirements calls target-owned plugin code (`Document::typeId()` already does; the new provider adds another such call). `declaredCommandAvailability()` must copy the immutable requirements and enabled state under `registry_mutex`, release the lock, then evaluate. No target virtual call may run under the command registry lock (`G2`, `G10`, `G11`).

### 2.4 Declarations never replace executable interfaces (G1, G4, G11)

- **What**: capability IDs are only the listable half. The command still casts the target to the interface it calls and returns `NotApplicable` if that interface or the operation is unavailable. The binding then asks the command's dynamic `availability()` as it does today.
- **Why**: an ID list can drift from an implemented interface, and structural capability does not imply a live device, a valid selection or a successful operation. The declaration is useful for early explanation, not proof of safe invocation.
- **Boundary**: a mismatch is a defect caught by tests; it must never be treated as permission to skip the cast or validation. A target that does not opt into the provider cannot satisfy declared capabilities, even if a command's cast might succeed; this is the deliberate migration cost of making the ability listable.

### 2.5 CLI output distinguishes requirement from target evidence (G4, G11)

- **What**: human and JSON `--list-commands` output includes both capability requirement arrays. The availability field continues to describe only the facts present in its `CommandAvailabilityContext`.
- **Why**: `CliApplication` supplies the current document but no view. It can evaluate document capabilities; it cannot report a view capability as present or absent. A command requiring a view remains unavailable as `NeedsView`, while its required view IDs remain visible as metadata.
- **Boundary**: do not add a tri-state availability answer or construct command instances for listing. If a future CLI host gains a real view target, the same evaluator can check it without changing the schema's meaning.

### 2.6 Capability sets are structural; dynamic refresh stays separate (G6, G10)

- **What**: the capability set describes what the target's type/contract implements for its lifetime. Selection, mode, backend readiness and other changing facts remain in `Command::availability()` and are refreshed through `notifyAvailabilityChanged()`.
- **Why**: a mutable capability list would require another invalidation protocol and could disagree with the interface between notifications. The existing dynamic channel already owns changing availability.
- **Boundary**: target replacement is evaluated from the newly resolved `CommandTarget`; no per-frame polling or mutable capability cache is introduced. One availability query checks each required ID once; the usual requirement sets are small, so no index or cache is proposed absent measurement.

### 2.7 The lifecycle is one closed path (G3, G5, G11)

- **What**: if adopted, command requirements must be stable for every instance of one registered command. When a registration probe succeeds, they are read once and cached in `RegisteredCommand` / `CommandInfo`. For a target, the evaluator asks the document/view provider only for the IDs the command requires. Dispatch and the binding use the same evaluator; a listing renders cached requirements and evaluates only against the target facts it actually has.
- **Why**: every fact has an owner and one path to each consumer; no command is constructed per CLI row and no consumer reimplements ID matching.
- **Boundary**: the binding's dynamic instance query remains an additional state check, not a second static-capability evaluator. The command still casts and operates through its ability interface. This flow does not yet close the failed registration-probe case in §6.4; do not describe T12 as complete until that case has a defined answer.

```mermaid
flowchart LR
	A[Command requirements] -->|registration probe once| B[Registered metadata cache]
	C[Document / view provider] -->|query required IDs| D[CommandRequirements evaluator]
	B --> D
	D -->|declared answer| E[Dispatch admission]
	D -->|declared + dynamic answer| F[CommandBinding]
	B -->|requirements + available target facts| G[CLI listing]
	E -->|run| H[Command casts ability interface]
	H --> I[Operation result]
	J[Dynamic state changes] -->|notifyAvailabilityChanged| F
```

### 2.8 The current shading buttons use the existing dynamic path (G3, G5, G8)

- **What**: if the product wants `set_shading_*` disabled on a view without a 3D area, implement the check in `ShadingModeCommand::availability(context)`: call the base answer first, resolve `gui::targetView(context.target)`, then check `gui::View3D`. Return `NotApplicable` with the existing explanation when the cast/control is missing. Keep the execute-side check as the final guard. A small private helper may share the target-to-control check between the two methods.
- **Why**: one bound item already asks the command instance and listens for availability refreshes. Five sibling buttons do not justify adding a target-wide ID vocabulary and changing the plugin ABI (`G8`, `G10`). The command already owns the ability it uses, so this stays local (`G1`, `G5`).
- **Boundary**: this answers the current GUI gap only. It does not make the ability visible to a factory-free bulk listing, and it does not change `vntest-cli`'s missing-view result.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Command requirements | Conditional candidate: commands declare required document and view capability IDs | not started |
| F2 | Target capability provider | Conditional candidate: documents and views answer membership for stable IDs | not started |
| F3 | Shared availability and listings | Conditional candidate: one evaluator checks IDs; cached command info exposes requirements | not started |

### 3.1.1 F1 Command Requirements

- **Behaviour**: evaluate each required capability ID using all-of semantics against the matching target layer.
- **Constraints** (C1, C2): IDs are namespaced, case-sensitive strings; document and view IDs are not interchangeable.
- **Requirements** (R1): each ID constant is defined by the SDK that owns the ability.
- **Acceptance** (T1, T2): a command requiring a document capability is refused without a document or when the ID is absent; the equivalent view cases are refused in the same way.
- **Caveats** (N1): the declaration is not a replacement for the command's interface cast.

### 3.1.2 F2 Target Capability Provider

- **Behaviour**: a target that implements `CommandCapabilityProvider` answers membership for a requested ID; absence of the interface means it supports none of the declared IDs.
- **Constraints** (C3): the query is a cheap, read-only membership check and cannot throw or allocate.
- **Requirements** (R2): concrete targets that advertise an ID also implement the ability interface named by that ID.
- **Acceptance** (T3): a test target's advertised IDs match its supported interfaces; an object without a provider advertises none.
- **Caveats** (N2): provider declarations are a deliberate mirror and must be kept synchronized with interface implementation.

### 3.1.3 F3 Shared Availability and Listings

- **Behaviour**: manager dispatch, `CommandBinding` and CLI listings consume the same cached `CommandRequirements`; CLI JSON and text render the capability fields.
- **Constraints** (C4): listings never instantiate commands; a view-less CLI cannot evaluate view capability support.
- **Requirements** (R3): newly added enum reasons are appended, and the CLI prints stable reason names.
- **Acceptance** (T4, T5): list a command with required IDs without invoking its factory; a CLI with no view reports `NeedsView` but still prints its required view IDs.
- **Caveats** (N3): a list reports declaration requirements, not dynamic availability; this matches the existing CLI contract.

## 4. Public Interface

These are proposed shapes, not approved signatures.

### 4.1 `CommandRequirements` and `CommandCapabilityProvider`

| Interface | Contract | Notes |
|---|---|---|
| `CommandRequirements::document_capabilities` | Required IDs implemented by the target document | Non-empty implies `needs_document`; all IDs required |
| `CommandRequirements::view_capabilities` | Required IDs implemented by the target view | Non-empty implies `needs_view`; all IDs required |
| `CommandCapabilityProvider::hasCommandCapability(const String& id) const noexcept` | Answers whether this target implements one stable capability ID | Optional on either target layer; absent means false |
| `CommandAvailabilityReason::MissingDocumentCapability` / `MissingViewCapability` | Identifies the target layer whose declared IDs did not satisfy the command | Append enumerators to preserve existing values |

### 4.2 Cached Metadata and CLI

| Interface | Contract | Notes |
|---|---|---|
| `CommandInfo::requirements` | Carries the effective capability requirements cached at registration | No factory needed for listing |
| `cliCommandListText()` / `cliCommandListJson()` | Prints required capability IDs and current-context declared availability | View requirements are reported, not evaluated when the CLI has no view |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- **C1** IDs use `<owner>/<ability>` with exactly one `/`; both components are non-empty lowercase ASCII and contain only letters, digits, `.`, `_` or `-`. Comparison is exact; wildcard and empty IDs are invalid.
- **C2** A command requires every ID in each non-empty list; an empty list adds no condition.
- **C3** Provider answers are stable for the target object's lifetime; the query is `noexcept`, side-effect-free and allocation-free.
- **C4** Document capability IDs are checked only against the document; view IDs only against the resolved view.

### 5.2 Requirements

- **R1** The ability owner defines the ID constant in its SDK header, and consumers reference that constant instead of repeating literals.
- **R2** A capability ID is never used instead of `document_types`, `HostCapability`, or `needs_view` presence.
- **R3** The interface cast and operation-level checks remain in the command; a declaration cannot make an unsupported operation safe.
- **R4** CLI output reports only what the listing context actually contains; it must not infer a view from a document.
- **R5** No call into a target or plugin provider occurs while `CommandManager` holds `registry_mutex`; copy cached command metadata under the lock and evaluate after release.
- **R6** A failed command metadata probe is never represented as a successful empty requirement declaration.

### 5.3 Invariants

- **N1** The capability list is a discoverability/availability mirror, not a second authority for invoking an ability.
- **N2** Dynamic facts are not encoded as capability IDs and continue to use the dynamic availability notification path.
- **N3** A missing capability is a `NotApplicable` availability result before command-body execution, not a persisted disabled preference.

## 6. Caveats and Traps

### 6.1 Mirror drift

- **How it fails**: a target advertises an ID but does not implement the corresponding interface, or implements an interface but omits its ID.
- **How to detect it**: the UI disables a command that could work, or enables one that will refuse at dispatch.
- **How to prevent it**: define IDs beside their owning interfaces and add tests that assert both `hasCommandCapability(id)` and the interface cast for each adopted capability. Treat this as a deliberate two-fact contract; no C++ reflection can remove the mirror.

### 6.2 Misusing IDs for dynamic state

- **How it fails**: a target changes its advertised set as selection, mode or backend state changes, but a binding retains a stale result.
- **How to detect it**: the displayed capability answer differs from `availability()` after a state transition.
- **How to prevent it**: keep provider IDs immutable; use the existing dynamic availability query and notification for changing facts.

### 6.3 Assuming the CLI has a presentation target

- **How it fails**: `--list-commands` reports a view ability as supported merely because a document is open.
- **How to detect it**: the listing context has `target.document` but `target.view == nullptr`.
- **How to prevent it**: expose the required IDs as metadata and let `NeedsView` answer availability; evaluate view IDs only when a view actually exists.

### 6.4 A failed registration probe looks like an empty declaration

- **How it fails**: a command factory throws or returns null during `listingMetadata()`, registration keeps the command with default metadata, and the CLI reports it as if it declared no requirements. T12 IDs are then absent from both listing and declared evaluation.
- **How to detect it**: compare `RegisteredCommand::requirements` with `Command::effectiveRequirements()` when a factory can be constructed; inspect the registration-probe warning and test a deliberately unavailable factory.
- **How to prevent it**: this does not block the current decision to defer T12. If the trigger occurs, prefer immutable `CommandRegistrationMetadata` supplied independently of a command instance and consumed by runtime evaluation, so a failed factory cannot erase the declaration. The narrower alternative is a `metadata_available` state in `CommandInfo` / CLI output, with availability reported as unknown and the guarantee explicitly limited to metadata-available commands. Never silently interpret unavailable metadata as an empty set. The choice is deliberately unresolved until a real consumer can establish whether it needs a complete or partial listing contract.

### 6.5 Target code runs under the registry lock

- **How it fails**: a capability query (or the existing document type query) calls back into `CommandManager`, deadlocking or extending a critical section with plugin code.
- **How to detect it**: a provider test that re-enters a read-only manager query hangs when evaluation is performed inside `registry_mutex`.
- **How to prevent it**: snapshot enabled state and `CommandRequirements` while locked; release the lock before calling `evaluate()` or any target virtual function. Add a bounded re-entrancy test for `declaredCommandAvailability()`.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Replace interfaces with a central enum or closed `ViewKind` | Reopens the taxonomy rejected for `G1` / `G9` and cannot represent per-instance implementations | `../decisions/ADR-2026-11-29-view-abilities-are-interfaces.md` |
| D2 | Use one unscoped context-ID set | Conflates document identity, document ability and view ability; callers cannot tell which target owns a missing ID (`G1`, `G4`) | `../decisions/ADR-2026-11-29-command-availability-is-declared.md` |
| D3 | Use only dynamic `Command::availability()` | The CLI listing intentionally does not instantiate every command, so the declared ability remains invisible there (`G4`, `G11`) | `../decisions/ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md` |
| D4 | Put requirements in a separate registration manifest | Creates a second source of truth outside the command that owns its requirements (`G1`, `G5`) | `../decisions/ADR-2026-11-29-command-availability-is-declared.md` |
| D5 | Add capability IDs to `HostCapability` | Confuses process-level facilities with per-document or per-view abilities and closes an intentionally open vocabulary (`G1`, `G9`) | `../design/appfw-app-hosts.md` §2.2 / §2.7 |
| D6 | Implement the static ID mirror now, before a target-aware bulk-listing consumer exists | Duplicates the interface contract, adds target virtual calls and public ABI surface, while dynamic availability already serves the only in-tree GUI consumer and the CLI has no view (`G1`, `G8`, `G10`) | — |

## 8. Tests and Acceptance

These are acceptance criteria only if T12 is reopened and adopted; they do not justify adding the capability channel by themselves.

| # | Criterion | Test case / command |
|---|---|---|
| T1 | Missing document/view presence is reported before missing capability; non-empty capability lists imply the corresponding presence requirement | `test_appfw` command-requirements cases |
| T2 | Every required ID must be present in the matching provider; an ID on the wrong target layer does not satisfy it | `test_appfw` capability-provider cases |
| T3 | `set_shading_*` uses the dynamic path: a plain view is greyed with a detail before click, a `View3D` view remains enabled, and dispatch still refuses a missing 3D area | `tests/test_gui/AppShellDisplayTest.cpp` + `tests/test_gui/test_gui.cpp` binding cases |
| T4 | If the static mirror is later adopted, a provider's ID answer and the corresponding interface cast agree for `gui::View3D` | `tests/test_gui/AppShellDisplayTest.cpp` |
| T5 | If the static mirror is later adopted, `--list-commands` does not instantiate command factories, prints required IDs, and reports `NeedsView` without claiming view support in a headless context | `tests/test_cli/CliApplicationTest.cpp` + `tests/test_cli/CliOutputTest.cpp` |
| T6 | If the static mirror is later adopted, JSON and text output use the same requirement and reason semantics | `tests/test_cli/CliOutputTest.cpp` |

## 9. Status and Evolution

### 9.1 Current Status

Recommendation: do not implement T12 now. The existing contract remains interface-based abilities, declared `CommandRequirements`, dynamic command availability and a headless CLI listing with no view target. The conditional API below is a design sketch, not an accepted extension.

### 9.2 Known Gaps and Backlog

T12 remains trigger-gated in `../backlog/appfw-cli.md`; its original rationale predates `CommandManager::commandAvailability()`. The GUI can already ask dynamic availability before a click. The CLI has no view target, so it cannot grey out a view ability from a target declaration. Reopen only when a target-aware bulk command catalog needs structural-ability filtering without per-command construction; measure that catalog's construction cost as part of deciding whether to adopt the candidate API.

### 9.3 Compatibility and Migration

No ABI change is recommended now. If the trigger occurs, adding requirement vectors changes public `CommandRequirements` / cached `CommandInfo`; the provider interface and appended availability reasons also extend the plugin SDK. Current `VN_APPFW_PLUGIN_ABI_VERSION` is `18u` (`Plugin.hpp`). Adoption requires a coordinated ABI bump and rebuild of every plugin, a CLI schema/reason update, and a resolved policy for failed registration metadata. Existing commands with empty capability lists must retain their current semantics.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/Command.hpp`: current requirements, target and availability contracts.
- `src/fw/appfw/src/Command.cpp`: one declared evaluator and stable check order.
- `src/fw/appfw/src/gui/CommandBinding.cpp`: full dynamic answer for GUI items.
- `src/fw/appfw/src/cli/CliApplication.cpp`: CLI listing uses cached declared answers and has no view target.
- `src/fw/appfw/src/cli/CliOutput.cpp`: human and JSON requirement output.
- `src/fw/appfw/sdk/vine/appfw/gui/View3D.hpp` and `src/plugins/app_shell/src/commands/ShadingModeCommands.cpp`: interface-owned 3D-area ability and its command-side cast.
- `tests/test_gui/AppShellDisplayTest.cpp`, `tests/test_gui/test_gui.cpp`, `tests/test_cli/CliApplicationTest.cpp`, `tests/test_cli/CliOutputTest.cpp`: current nearest consumer and query/listing coverage.

### 10.2 Documents and ADRs

- `../design/appfw-app-hosts.md` §2.7, §2.8, §6.11, §6.12, §9.2.
- `../design/appfw-command-binding.md` §2.4, F2 and F6.
- `../design/appfw-command-manager.md` F8 and §4.1.
- `../design/app-vntest-cli.md` §5.1 and §6.10.
- `../decisions/ADR-2026-11-29-view-abilities-are-interfaces.md`.
- `../decisions/ADR-2026-11-29-command-availability-is-declared.md`.
- `../decisions/ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md`.
- T12 was introduced in commit `03b099d7` with the explicit trade-off that an interface is authoritative but not listable; the dynamic instance-query path was added later in commit `d4c93f6`.
- T12 was introduced in commit `03b099d7` with the explicit trade-off that an interface is authoritative but not listable; the dynamic instance-query path was added later in commit `d4c93f6`. The latter changes the GUI-consumer analysis: a bound item can now ask the command before click.

### 10.3 External References

- [VS Code: when clause contexts](https://code.visualstudio.com/api/references/when-clause-contexts) — commands and contributions can depend on context keys; extensions can update custom keys with `setContext`. This demonstrates a dynamic context channel, but its expression language and mutable key-value store are not adopted: Vine already has typed requirements and a producer notification path.
- [Blender Python API: `bpy.types.Operator`](https://docs.blender.org/api/current/bpy.types.Operator.html) — `Operator.poll(context)` answers whether an operator can run, and `poll_message_set()` can explain a failed poll. This supports a context-owned availability check and user-facing refusal detail; it does not provide Vine's separate cached declaration for a factory-free bulk listing.
