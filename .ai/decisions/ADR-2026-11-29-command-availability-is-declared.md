# ADR-2026-11-29: command availability is declared requirements

- Status: accepted (partly superseded: the `view_kinds` / `DocumentView::viewKind()` element is replaced by `ADR-2026-11-29-view-abilities-are-interfaces.md`; the dynamic-provider deferral is closed by `ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md`; the declared-requirements decision stands)
- Date: 2026-11-29
- Related: `../design/appfw-app-hosts.md`, `../design/appfw-command-binding.md`, `../design/appfw-command-manager.md`, `../design/appfw-plugin-system.md`

## Background

`CommandStatus::NotApplicable` is the current contract: a command looks at the execution context and decides whether the request applies. `Command.hpp` states the decision deliberately - the SDK carries no applicable-document-type metadata, the filter lives next to the logic that needs it, and the command vtable stays unchanged for plugins built against an earlier ABI.

A second product breaks that arrangement. `app_shell` is a shell, not a GUI-only plugin: it owns text commands (`list_commands`, `show_help`, `show_render_backends`), document commands (`switch_document`, `close_document`) and GUI commands (`show_commands`, `show_config`, `show_plugins`, `about`, `show_document_types`). The plugin's `load()` already no-ops without a window and its commands are statically registered, so the console host can run the first group; the second must refuse. `model_viewer`'s shading commands already carry `NeedsView` and a hand-written `target.document->typeId() != "model"` guard. `CommandBinding` greys an item out only for `NeedsDocument` / `NeedsView`, and the CLI has no way to list why a command would refuse.

The missing facts are not one flag: target presence, document type, view kind, host capability and interactive input. Each new fact currently becomes another hand-written body check and another surface that cannot see it.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep command-owned `NotApplicable` only | No ABI change; the body owns the whole decision | The UI cannot grey the item out; the CLI cannot list the reason; every command repeats the document-type/view/host check; `app_shell` GUI commands can crash in a console host |
| B. Declared `CommandRequirements` on `Command` + default `availability()` (chosen) | One source of truth on the command; one evaluator for manager, binding and CLI; the body still owns dynamic checks | `Command` vtable grows; every plugin rebuilds; the command must keep requirements and body in step |
| C. Registration-time external requirements | No `Command` vtable change | A second source of truth that can disagree with the body; registration probes and plugin metadata grow |
| D. String `when` expression language | Very expressive; familiar from VS Code | Reopens name resolution, evaluation order, type checking and diagnostics; over-design for five known facts |
| E. Qt Creator-style context-id set | Extensible; one active set | Untyped ids lose the document-type/view-kind distinction the UI must explain; every producer must maintain the set |

## Decision

Adopt B.

`CommandRequirements` is a typed value on the command:

- `needs_document` - the target has a document.
- `document_types` - the current `Document::typeId()` must be in the set; empty means any type.
- `view_kinds` - a `ViewKind` bitmask (`ThreeD`, `TwoD`, `Table`, `Text`, `Any`); `CommandFlags::NeedsView` means `ThreeD`.
- `host_capabilities` - a `HostCapability` subset (`Widgets`, `Render`); empty means any host.
- `interactive` - the command always prompts, so a non-interactive `UserIO` refuses it.

`Command::requirements()` defaults from `CommandFlags::NeedsDocument` / `NeedsView`, so every existing command keeps working. `Command::availability(context)` defaults to `requirements().evaluate(context)`; a command overrides it only for dynamic state (selection count, edit mode, backend state), and its answer carries a `CommandAvailabilityReason` and a `detail`.

One evaluator serves three consumers:

- `CommandManager` evaluates before the command body and returns `NotApplicable` with the reason.
- `CommandBinding` evaluates the same value for enabled state and tooltip.
- `--list-commands` prints the requirements and the current answer.

The command body still returns `NotApplicable` when the context changes between the check and the run. The declared requirements are the framework-visible half, not a replacement for the body's final judgement.

`CommandContext` is the dispatch snapshot the evaluator reads: `Application*`, `CommandTarget`, `document_type`, `host_capabilities` and `interactive`. `CommandTarget` gains `view_kind`; `DocumentView` gains `viewKind()`. No `PluginInfo::host_requirements` field is introduced: `app_shell` loads in every host, and a GUI-only command declares `Widgets`.

## Consequences

- Good: a GUI command in the CLI is refused before its body with a reason; the binding and the CLI agree; the document-type and view-kind checks stop being hand-written; `app_shell` keeps its headless commands.
- Bad / cost: the plugin ABI becomes 11u (`Command`, `CommandExecutionContext`, `CommandTarget`, `DocumentView` change); every plugin rebuilds; a command that declares a requirement and forgets to keep the body in step can still disagree.
- Bad / cost: the binding evaluates declared requirements only; a dynamic `availability()` may still refuse after the click. A dynamic provider is backlog until a consumer exists.
- Trigger (when to reopen): a command needs a condition that cannot be typed as target/document-type/view-kind/host-capability/interactive, or a second product needs a different evaluator. Add a typed field or a dynamic provider; do not add a string DSL.

## Evidence

- `ShadingModeCommands.cpp` carries both `CommandFlags::NeedsView` and a manual `document->typeId() != ModelDocument::kTypeId` guard - the second check is the one this ADR moves into requirements.
- `ShowCommandsCommand.cpp`, `ShowConfigWindowCommand.cpp`, `ShowPluginsCommand.cpp`, `AboutCommand.cpp` and `ShowDocumentTypesCommand.cpp` construct GUI dialogs; a console host has no `Widgets`. `ListCommandsCommand.cpp`, `ShowHelpCommand.cpp`, `ShowRenderBackendsCommand.cpp`, `ClearCommand.cpp`, `SwitchDocumentCommand.cpp` and `CloseDocumentCommand.cpp` use only `UserIO` / `DocumentManager` and stay runnable.
- `CommandBinding.cpp` combines `isCommandEnabled` with `NeedsDocument` / `NeedsView` only; it is the second implementation of the availability rule.

## Superseded in part (2026-11-29)

The `view_kinds` element was reversed on the same day. `ViewKind` was a closed presentation taxonomy in the core SDK that duplicated the view's own `renderControl()` answer and had one test-only producer; `CommandRequirements` now carries `needs_view` (presence) and a target's abilities are asked of the object through an interface it derives (`ADR-2026-11-29-view-abilities-are-interfaces.md`). The rest of this decision - typed declared requirements, one evaluator for the manager / binding / CLI, and dynamic refusal by the command - is unchanged.
- `AppShellPlugin::load()` returns when `MainWindow::current()` is null, while its commands are registered statically - the plugin already loads headless.
- `Command.hpp`'s `NotApplicable` note is the prior decision this ADR replaces; git keeps the old wording.

## Superseded in part (2026-11-30)

The dynamic-provider deferral is closed. The trigger this ADR recorded - a command needs a condition that cannot be typed as target / document-type / host-capability / interactive - is the ordinary case for editor-like commands, and leaving it to the dispatch leaves every UI clickable until it is refused. `CommandManager::commandAvailability()` now asks the command's own `availability()` on a throwaway instance, `declaredCommandAvailability()` keeps the cheap listing answer, and `availabilityChanged` / `notifyAvailabilityChanged()` carry the refresh (see
`ADR-2026-11-30-dynamic-command-availability-is-asked-of-the-instance.md`). The declared-requirements decision itself - one typed value on the command, one evaluator for manager / binding / CLI, dynamic refusal by the command - is unchanged.
