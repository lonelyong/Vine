# ADR-2026-11-29: view abilities are interfaces, not a taxonomy

- Status: accepted
- Date: 2026-11-29
- Related: `../design/appfw-app-hosts.md`, `../design/appfw-command-manager.md`, `../design/appfw-command-binding.md`, `../design/app-vntest-cli.md`, `ADR-2026-11-29-command-availability-is-declared.md` (partly superseded), `ADR-2026-10-24-command-target.md`

## Background

The declared-availability decision gave a command a `view_kinds` bitmask and a view a `viewKind()` label, so "this command needs a 3D area" became a framework-owned taxonomy. Three problems surfaced:

- The label duplicated a fact the view already answers: `DocumentView::renderControl()` IS the 3D area; a `ThreeD` view whose device is down has no usable area, so the label and the truth can disagree (G1).
- The framework never creates, routes or renders views; it only compared labels. The only non-`ThreeD` producer in the tree was the test fixture built to exercise the taxonomy, and its values (`TwoD`, `Table`, `Text`) had no other producer (G8).
- The taxonomy is closed: every new presentation kind or ability edits the core SDK header (G9) and still cannot express per-instance state.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep `ViewKind`, add a value per ability | One comparison point; listable before dispatch | The core enum becomes the union of every plugin's features, cannot express per-instance ability, and every addition is an SDK change (G9) |
| B. Ask the object: capability interfaces (chosen) | No central vocabulary; the cast is the capability answer; plugin-private and cross-plugin abilities both expressible | Not listable before dispatch; an interface change is an ABI change |
| C. Declared capability id set now | Listable and grey-out-able | No consumer yet; an untyped set every producer must maintain (G8) |
| D. Dynamic predicate on the command | Fully dynamic | Not listable, not evaluable by the binding, crosses the ABI as a callback (G7, G4) |

## Decision

Adopt B.

- `CommandTarget` carries the document and the view as references only; `view_kind` is removed.
- `CommandRequirements` keeps the facts the framework owns: target presence (`needs_document`, `needs_view`), document types (identity), host capabilities and interactive input. A non-empty `document_types` implies `needs_document`.
- `CommandFlags::NeedsView` means "the dispatch resolved a presentation target"; what that presentation can do is asked of the view.
- A command that needs an ability casts the object that owns it - `obj_cast<T>(target.document)` for a document ability, an interface implemented by `gui::targetView(target)` for a view ability (the 3D area is `gui::View3D`) - and returns `NotApplicable` with a detail when the cast fails. The cast and the use are the same type, so "cannot see the declaration" and "cannot call the operation" are the same fact.
- The interface lives with the concept's owner: a plugin-private ability in the plugin's header, a cross-plugin ability in the shared SDK (`gui/`), where it is part of the plugin ABI.
- A declared capability id set (option C) stays backlog with a trigger: a command must be greyed out before dispatch on an ability, and a dynamic provider is not enough because it needs an instance.

`DocumentView::viewKind()`, `ViewKind`, `CommandTarget::view_kind`, `CommandRequirements::view_kinds` and `CommandAvailabilityReason::WrongViewKind` are removed, and `DocumentView::renderControl()` moves to the `gui::View3D` interface. The plugin ABI becomes 14u: 13u changed the two struct layouts and the view vtable (taxonomy removal), 14u changed the view vtable again (interface extraction).

## Consequences

- Good: one answer per question - identity (`document_types`, a registry key) versus ability (an interface) - and no framework taxonomy (G1, G9). Document types stay usable by the registry, openers and listings, while an "anything exportable" command stops listing type ids.
- Good: `model_viewer`'s shading commands already kept a `renderControl()` check; it becomes the only check instead of a second one beside the label.
- Bad / cost: an ability cannot be listed or greyed out before dispatch; the refusal arrives at dispatch start with the command's own detail. The item stays clickable.
- Bad / cost: a cross-plugin interface is ABI surface. Adding a method breaks implementors, so a new ability gets a new interface (or an appended method with a version bump).
- Trigger (when to reopen): a command must be greyed out before dispatch on an ability. Then add the open id set (option C) as a declared mirror, still owned by the side that provides the ability.

## Evidence

- `src/fw/appfw/src/Command.cpp`: `evaluate()` checks presence, derives the document requirement from `document_types`, and compares no kind.
- `src/fw/appfw/sdk/vine/appfw/gui/DocumentView.hpp`: no `viewKind()`; the class doc names the interface rule and points here.
- `src/fw/appfw/sdk/vine/appfw/gui/CommandTarget.hpp`: the resolver copies the document and the view references only.
- `tests/test_gui/DocumentViewTest.cpp`, `tests/test_gui/test_gui.cpp`, `tests/test_cli/CliOutputTest.cpp`: fixtures no longer override `viewKind()`; the CLI listing asserts `needs_view`; `GuiTest.DeclaredDocumentTypeImpliesTheDocumentRequirement` pins the derived document requirement.
- `src/fw/appfw/sdk/vine/appfw/gui/View3D.hpp`: the 3D-area ability interface (`renderControl()`), derived by a view that has a render area; its key function lives in `src/fw/appfw/src/gui/View3D.cpp` so the typeinfo is emitted once for cross-plugin casts.
- `src/plugins/model_viewer/src/commands/ShadingModeCommands.cpp`: a failed cast to `gui::View3D` is the ability check.
  - 2026-11-30: the commands moved to `src/plugins/app_shell/src/commands/ShadingModeCommands.cpp` when display modes
    became a base capability of the shell; the failed-cast rule is unchanged.
- `src/fw/appfw/sdk/vine/appfw/Plugin.hpp`: ABI 14u (13u removed the taxonomy; 14u moved the 3D area out of `DocumentView`).
