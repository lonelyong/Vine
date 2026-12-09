# appfw command input forms

> **Status**: proposal — design for review, not implemented. `../design/appfw-command-arguments.md` stays the current design until this lands.
> **Last verified**: 2026-12-09
> **Scope**: the collection seam (`CommandInputRequest`, `UserIO::readInputAsync`), the product-supplied form (`CommandInputForm`), its host registry (`CommandInputFormRegistry`), and the `robotstudio` `add_link` consumer. The declared parameter grammar, dispatch validation, the console/CLI entries and the document model do not change.
> **Sources**: `UserIO.hpp`, `VisualUserIO.hpp`, `VisualUserIO.cpp`, `CommandParameterDialog.hpp`, `CommandParameterDialog.cpp`, `CommandTarget.cpp`, `GuiApplication.hpp`, `GuiApplication.cpp`, `CommandManager.hpp`, `CommandManager.cpp`, `CommandDeclaration.hpp`, `CommandAvailability.hpp`, `CommandGrammar.hpp`, `AddLinkCommand.cpp`, `DeviceEdit.cpp`, `DeviceKinds.hpp`, `Device.cpp`.
> **Converts into**: `../design/appfw-command-arguments.md` — new design points 2.21 and 2.22, feature F17, constraints C16-C18, requirements R14-R16, invariants N8-N9, rejected options D15-D19 and test T19 (§9.1 has the map); then this file is deleted and git keeps it.
> **Backlog**: `../backlog/appfw-command-arguments.md` T19.

## 1. Overview

### 1.1 Problem and background

`executeCommandFromUi()` is the GUI's one command entry. For a command that declares parameters it reads the declaration from the registration cache and asks `UserIO::readInputAsync()`, whose visual implementation builds a `CommandParameterDialog` from it (`appfw-command-arguments.md` 2.11, 2.15). That form is generated from a table that is fixed for the process lifetime, and correctly so: the same table is the grammar the CLI, help and completion read.

A product command can need input the table cannot express. `robotstudio`'s `add_link` is the first: the parent must be chosen from the links of the definition that is open right now. The candidate list is a fact of the dispatch target, not of the declaration — `CommandInfo::parameter_sets` is cached at registration and immutable, and `CommandParameter::choices` names fixed spellings only. The demand is therefore not "more declaration" but "a presentation that reads the target".

The framework already anticipated this: `appfw-command-arguments.md` §9.2 records "a product-supplied editor (a per-command panel richer than the generated form)" as absent, and `../backlog/appfw-command-arguments.md` T19 states the shape — the product registers its own panel, the visual collector prefers it, and the panel still answers `CommandArguments` for the one validator. This page designs that mechanism.

The grammar batch that landed beside it (2.17-2.20) sharpens the boundary this page builds on: what a command *declares* is SDK and what the framework *computes* from it is mechanism (2.19); `CommandArgumentReading` is the one reading of a token list every reader shares, and it only classifies (2.18); `CommandTarget` sits in `CommandAvailability.hpp` because it is the subject both halves need (2.20). A form is downstream of all three — a consumer of the declaration, a presentation of the ask, and the first reader of a request's target.

### 1.2 Goals

- A product presents one command's input with its own form; the command body does not change and does not learn about widgets.
- The declaration stays the one grammar: a form presents it, never replaces or extends it.
- A form reads the live dispatch target (the open definition), so choices that exist only at run time become possible.
- One collector, one interaction slot, one validator: cancellation, shutdown and a second click behave exactly as they do for the generated form.
- The console, the CLI and every programmatic entry keep working from the declaration alone.

### 1.3 Non-goals

- No layout or field framework for forms: a form is the product's own widget; the framework offers no palette, no preview hook, no wizard state machine (`G8`).
- No change to the declaration: no dynamic `choices`, no "visible" flag, no per-document parameter table (D2).
- No second command entry and no second grammar: a form's answer is validated by the same function as a CLI line.
- No per-document-type form registration: a form reads its target and decides; the table is keyed by command name only (D4).
- No console form: the console keeps prompting item by item.

### 1.4 One-paragraph conclusion

A command's input is asked through one request that names the command, the sets to ask and the dispatch target. The visual collector answers that request with a form: a registered `CommandInputForm` when the product supplied one, the generated `CommandParameterDialog` otherwise. A form is a presentation with no grammar and no model access; it answers the call's arguments, owns nothing, and is created and destroyed by the collector for one read. The declaration remains the only grammar, the dispatcher remains the only validator, and the CLI remains a complete way to run every command.

```mermaid
sequenceDiagram
    participant Item as ribbon/Backstage item
    participant Entry as executeCommandFromUi
    participant IO as VisualUserIO
    participant Forms as CommandInputFormRegistry
    participant Form as CommandInputForm
    participant Mgr as CommandManager
    Item->>Entry: click(name)
    Entry->>Mgr: canonicalName(name), commandParameters(name)
    Entry->>Entry: resolveCommandTarget(window)
    alt no declaration and no form
        Entry->>Mgr: executeDetached(name, target)
    else something to ask
        Entry->>IO: readInputAsync({name, title, sets, target})
        IO->>IO: claim the interaction slot
        IO->>Forms: createForm(request)
        alt a form is registered and answers
            Forms-->>IO: CommandInputForm
        else none, or the factory declined
            IO->>IO: build CommandParameterDialog
        end
        IO->>Form: askModeless(answer)
        Form-->>IO: arguments or nothing
        IO->>IO: destroy the form, release the slot
        IO-->>Entry: arguments (or nothing)
        opt answered
            Entry->>Mgr: executeDetached(name, arguments, target)
        end
    end
```

## 2. Design points

### 2.1 The declaration is the grammar; the form is a presentation (G1, G12)

- **What**: `CommandParameterSet` stays the only description of a command's input. A form is a *reader* of the declaration plus whatever the target says about the choices it offers.
- **Why**: two descriptions of "what this command accepts" drift the moment one changes, and the CLI and help read the declaration, so they must agree with the GUI (`G1`). The name says "form", not "editor": in this tree an editor edits a model (`GeometryEditForm`, `DeviceEdit`), while a form asks for input and writes nothing (`G12`). The grammar batch states the same shape one level down: `CommandArgumentReading` classifies a line for the parser and the completer and never converts or refuses (2.18); a form presents a declaration for the collector and the user and never parses or validates. One interaction, one presenter.
- **Boundary**: a form shows what the user states. It may omit a parameter — the call then leaves it absent, and the declaration's default or the command's own rule supplies it — and it never supplies a value the user could not see in the form. It may not declare kinds, defaults, ranges or rules.

### 2.2 One collection request, and it carries the dispatch target (G4, G10)

- **What**: `UserIO::readInputAsync(const CommandInputRequest&)` is appended after the three-parameter one. `CommandInputRequest` carries `command` (canonical), `title`, `sets` (what to ask) and `target` (the document and view the dispatch resolved). Both prompting entries — the GUI item and the console dispatcher — build one. It is a request object rather than a fourth parameter because the four facts are one ask (`G12`), not because a fifth is expected.
- **Why**: the three loose parameters cannot carry the document a dynamic choice list is a fact of. A form resolving `MainWindow::current()` for itself would answer "what is current when the form shows" instead of "what the dispatch resolved", which is exactly the unwritten convention `G4` forbids. An appended virtual keeps every existing slot index, so a host built against the older header keeps its override (`G10`).
- **Boundary**: the request borrows its declaration (a span); the caller keeps it alive until the returned task completes, and a form copies what it keeps. The console path passes an empty target, because a console entry resolves none. A form opened for one target keeps describing that target even if the user switches tabs meanwhile — the dispatch it answers also goes there, which is the same rule `CommandTarget` already states for an awaiting command.

### 2.3 The host owns the form table; the generated form is the fallback (G1, G5, G8, G9)

- **What**: `CommandInputFormRegistry` is a `GuiApplication` table, a sibling of `DocumentViewRegistry` and named after the type it holds (`DocumentView` → `DocumentViewRegistry`, `CommandInputForm` → `CommandInputFormRegistry`): canonical command name to factory. `VisualUserIO` asks it first and falls back to `CommandParameterDialog`. A factory may answer null, and the collector then uses the generated form.
- **Why**: "which form presents this command" is a fact of the host's UI, not of the command, so a plugin registers it where it registers its views (`G5`). The consumer exists today (`add_link`), which is `G8`'s test for the extension point. One table with a fallback means a form is an addition, never a requirement: a command with no form still runs (`G9`). The SDK boundary of 2.19 gives the same answer: a product *implements* a form and *registers* it, so the base and the table are authoring vocabulary; nothing here enters the core SDK except the request record and one appended virtual, and no operation on a declaration is added (`G1`).
- **Boundary**: GUI only — a headless host has no table and the console never consults one. A duplicate registration is refused rather than replacing (a form is that command's policy, not a stack). The command's owner need not be the one registering, the same freedom `DocumentViewRegistry` gives a view's author. The plugin removes its rows in `unload()`, because the factory's code lives in its library (`G10`).

### 2.4 A form answers the call; dispatch owns the canonical record (G1, G4)

- **What**: the answer is `std::optional<CommandArguments>` — the arguments of the call (tokens, or typed values), or nothing when the user cancelled. The dispatcher validates, fills defaults, orders and canonicalizes them exactly as it does for a typed call. The only check a form may make itself is "a required field is blank".
- **Why**: the canonical form is dispatch's fact (`C10`). A form that had to emit declaration order would duplicate a rule it does not own, and a form that validated would be a second refusal path with its own wording (`G1`, `G4`).
- **Boundary**: a form never mutates a document, never dispatches and never reports the command's outcome; it is one interaction that returns values.

### 2.5 One form per read, owned by the collector (G10, G11)

- **What**: the collector creates the form when the read starts (on the application thread), owns it for the read, and destroys it after the answer, on cancellation or at shutdown. A form never deletes itself; the collector takes the answer handler before it destroys anything.
- **Why**: a form is the shape of *one* command's input, so reusing an instance would need a reset rule per form type. Ownership in one place is what makes cancellation and shutdown end a read exactly once (`G10`), and a form that outlived its read would be a widget nobody can answer (`G11`).
- **Boundary**: `Window::close()` is the collector's dismissal; the form's own Cancel or close path answers nothing. The form must not be parented to a widget that can die first — the read owns the form.

### 2.6 What a form may decide: presentation, not policy (G5, G7)

- **What**: a form decides which declared parameters it shows, in which widget and order, what it prefills from the target, and which values it leaves absent. An absent optional parameter keeps its meaning, and the command's own default and dynamic rule then apply.
- **Why**: the point is to absorb presentation complexity where the document lives, instead of teaching the command about a widget or growing a per-command flag on the declaration (`G7`). "An absent parent names the selected link, else the base link" is a command/kit rule; the form's initial row names that rule and sends nothing, so the rule keeps one owner (`G1`, `G5`).
- **Boundary**: a form does not decide what a value means, what a valid range is, or what an edit does. It presents declared parameters plus the target's facts.

### 2.7 Registration lifetime follows the plugin (G10)

- **What**: `registerForm()` answers false for an empty name, a null factory or a taken command; `unregisterForm()` removes one; the registry owns the factories by value.
- **Why**: a `std::function` registered by a plugin points into that plugin's code. The framework cannot know when a library goes away; `Plugin::unload()` is the contract point, and `robotstudio` already clears its close question, quit gate and Backstage there (`G10`).
- **Boundary**: the registry does not track owners; a product that forgets `unregisterForm()` leaves a dangling factory, and the caveat names the test that catches it.

### 2.8 The non-visual entries do not change (G6, G9)

- **What**: the console dispatcher, the CLI one-shot, the C++ entries and child commands keep the declaration as their only input. They pass an empty target, and a console I/O has no form table at all; a visual I/O that has one may answer with a form only when that form needs no target (C16).
- **Why**: a script must behave the same whether or not a window is up, and a form is not a prerequisite for running anything (`G6`). This refinement adds a presentation; it must not fork the invocation matrix (`F12`).
- **Boundary**: a command whose only usable input is its form cannot exist here — every declared command runs from the declaration, and every undeclared command runs from its tokens.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | The collection request | `CommandInputRequest` carries command, title, sets and target; one appended `UserIO` virtual reads it | not started |
| F2 | The form table | `CommandInputFormRegistry` on `GuiApplication`, canonical names, duplicate refused, unregister for unload | not started |
| F3 | The form contract | `CommandInputForm` answers once, modeless, no grammar, no model write | not started |
| F4 | Collector precedence | registered form, then the generated one; one slot and one cancellation path | not started |
| F5 | The GUI entry | canonical name, target in the request, a form asked even when the declaration is empty | not started |
| F6 | `add_link`'s form | parent from the open definition, joint from the declaration, base case sends no parent | not started |

### 3.1.1 F1 The collection request

- **Behaviour**: `readInputAsync(const CommandInputRequest&)` is the collector's request shape. Its default implementation forwards to the three-parameter virtual, so an implementation compiled against the older header keeps working; `VisualUserIO` overrides the request form and the three-parameter override forwards into it with an empty target. The console dispatcher passes the missing-required subset it already builds; the GUI entry passes the command's whole declaration.
- **Constraints** (C16): the request borrows; the caller keeps the declaration alive until the task completes; a form copies what it keeps.
- **Requirements** (R14): a host that overrides only the three-parameter virtual answers requests through its own override; a host that overrides neither keeps the console behaviour.
- **Acceptance** (T19): a request reaches the base default and the visual implementation; a three-parameter call forwarded into the request answers the same values.
- **Caveat**: `sets` is what to ask, not the full declaration — the console's subset is legal, so a form presents what the request names and leaves the rest absent. The target may be empty (the console dispatcher resolves none, and a three-parameter call carries none), so a form that depends on it answers null — the collector then uses the generated form — or presents only the parameters that need no target.

### 3.1.2 F2 The form table

- **Behaviour**: `CommandInputFormRegistry::registerForm(command, factory)` inserts one factory under a canonical command name; `unregisterForm(command)` removes it; `hasForm(command)` reports the row; `createForm(request)` builds the form or answers null when no row exists or the factory declines. The table lives on `GuiApplication` (`commandInputFormRegistry()`); it is a member of the application data, so it exists before `initialize()` creates the user IO, and `GuiApplication::createUserIO()` binds it to the `VisualUserIO` it creates — a product never binds one.
- **Constraints** (C16): application thread only; registration by canonical name; a duplicate, an empty name or a null factory is refused.
- **Requirements** (R15): the plugin removes every row it registered in `unload()`.
- **Acceptance** (T19): duplicate refused; unregister restores the fallback; a null answer falls back.
- **Caveat**: the table does not know plugin ownership (2.7). A factory that throws is caught and logged at the lookup — the same treatment a throwing command factory gets — and the collector falls back to the generated form rather than leaving the read parked.

### 3.1.3 F3 The form contract

- **Behaviour**: `CommandInputForm` is a `Window` with one pure virtual, `askModeless(AnswerHandler)`. It shows itself modelessly and answers exactly once: the call's `CommandArguments`, or `std::nullopt` on cancel or close. `CommandParameterDialog` becomes the generated implementation of the same interface, so the collector holds one type.
- **Constraints** (C16): no grammar, no validation beyond a blank required field, no document write, no dispatch; the form does not delete itself.
- **Requirements** (R14): every command still runs without a form; the form is never the only way to invoke it.
- **Acceptance** (T19): the answer is validated once; cancel starts nothing; a form closed by its owner releases the read.
- **Caveat**: the form must not be parented to a widget that can die first — the collector owns it (2.5). An answer dispatch refuses is reported after the form closed; the form does not reopen, because the one validator has no UI (N9).

### 3.1.4 F4 Collector precedence

- **Behaviour**: `VisualUserIO::readInputAsync(request)` claims the interaction slot, resolves the form (registered, else generated), shows it, and answers once. The slot, the modeless form, `hasPendingInput()` and `cancelPendingInput()` behave exactly as they do for the generated form today; the generated dialog is created per read instead of reused.
- **Constraints** (C9): a second read while one is open is refused before any form exists; shutdown closes the form and releases the waiter.
- **Requirements** (R14): the collector is the only place that knows both forms exist.
- **Acceptance** (T19): the slot rules, the cancellation and the fallback.
- **Caveat**: an empty request with no form answers an empty record without creating a widget.

### 3.1.5 F5 The GUI entry

- **Behaviour**: `executeCommandFromUi()` resolves the canonical name once (`CommandManager::canonicalName()`), resolves the target, reads the declaration, and dispatches immediately only when the declaration is empty **and** no form is registered. Otherwise it awaits `readInputAsync({name, title, sets, target})` and dispatches the answer from the continuation.
- **Constraints** (C9): the fast path stays for commands with nothing to ask; a form may exist for a command with no declaration. The values overload `executeCommandFromUi(name, values)` never consults the table: the surface already stated the call, so there is nothing left to present.
- **Requirements** (R9): the declaration is still read from the registration cache, so no form path instantiates a command.
- **Acceptance** (T19): an undeclared command with a form is asked; an undeclared command without one dispatches directly.
- **Caveat**: a form registered under an alias is not found unless it is registered under the canonical name; the entry resolves first, so registration uses canonical names.

### 3.1.6 F6 `add_link`'s form

- **Behaviour**: `AddLinkForm` implements `CommandInputForm` and is registered for `add_link` in the plugin's `load()` (Widgets capability) and removed in `unload()`. It reads `request.target.document` as a `DeviceDocument`, fills the parent combo from `device->links()` in chain order, and fills the joint combo from the declaration's `choices` (or from `LinkJoint`). The name row is required; the parent's initial row names the command's own rule ("selected link, else base") and sends no `--parent`; the joint's initial value is the declaration's default.
- **Constraints** (C16): the form shows the definition's facts and the declared values; it does not re-derive "selected link, else base" — the command and `kit::addLink` own that rule.
- **Requirements** (R14): `add_link` keeps its declaration (`name`, `parent`, `joint`), so the CLI and the panel's value entry produce the same call.
- **Acceptance** (T19): the form lists the open definition's links, sends the chosen parent and kind, and the base case sends no parent.
- **Caveat**: an installed definition always has a base link — `Device::initDevice` refuses "no base link found", and `deviceKinds()` creates one named `base` — so the product never meets a zero-link definition. The kit's empty-parent branch stays the rule for an uninitialised device; "the first link has no parent and no kind" is therefore a state the GUI cannot reach while `create_device` pre-creates `base`, and making the first `add_link` create it is a `create_device` decision (a definition without links, and `Device::initDevice`) rather than a form decision.

## 4. Public interface

### 4.1 `CommandInputRequest`

A new `vine/appfw/CommandInputRequest.hpp`, for the reason 2.19 gives a header of its own: one question, one owner. Its readers are the collector, the GUI entry, the console dispatcher and a product's form, and a form must not include `UserIO.hpp` to name the value it is constructed with — that would pull the host's whole interaction contract (every read, the slot, the cancellation) into a product widget. The header includes `CommandDeclaration.hpp` (the sets) and `CommandAvailability.hpp` (the target): naming `CommandTarget` rather than a second pair of pointers keeps one definition of what a dispatch acts on (`G1`), and 2.20 already places that type in the lower header for both halves to share. The cost is named: every `UserIO` consumer now includes the availability vocabulary, which is a lower header with no coroutine in it.

| Interface | Contract |
| --- | --- |
| `String command` | canonical command name; what the form table is keyed by and what a title falls back to |
| `String title` | the command's description, used as the form's title; a host falls back to a generic caption when empty |
| `std::span<const CommandParameterSet> sets` | what to ask: the whole declaration (GUI entry) or the still-missing subset (console dispatcher); borrowed |
| `CommandTarget target` | the document and view the dispatch resolved; every layer may be null (a console entry carries none) |

### 4.2 `CommandInputForm`

A new `vine/appfw/gui/CommandInputForm.hpp`: the abstract base carries the answer contract and nothing else, and the object-meta chain follows the class chain — `CommandInputForm` declares its own meta, and `CommandParameterDialog`'s `VN_OBJECT_META_IMPL` names it as the base instead of `Window`.

| Interface | Contract |
| --- | --- |
| `using AnswerHandler = std::function<void(std::optional<CommandArguments>)>` | called exactly once, on the application thread |
| `askModeless(AnswerHandler)` | shows the form and answers once; the collector owns the instance and dismisses it with `Window::close()` |
| `CommandParameterDialog : CommandInputForm` | the generated implementation; keeps `setDeclaration(title, sets)` as its filler |

### 4.3 `CommandInputFormRegistry`

A new `vine/appfw/gui/CommandInputFormRegistry.hpp`: the table owns the factories, never the forms. It is host data, not an operation on a declaration, so 2.19's "mechanism stays out of the SDK" does not apply — a product registers into it.

| Interface | Contract |
| --- | --- |
| `using Factory = std::function<std::unique_ptr<CommandInputForm>(const CommandInputRequest&)>` | builds one form; may answer null to defer to the generated form |
| `bool registerForm(const String& command, Factory)` | false for an empty name, a null factory or a taken command |
| `bool unregisterForm(const String& command)` | removes the row; false when absent |
| `bool hasForm(const String& command) const` | whether a form is registered under that canonical name |
| `std::unique_ptr<CommandInputForm> createForm(const CommandInputRequest&) const` | one form, or null; application thread only |

### 4.4 Host and manager additions

| Interface | Contract |
| --- | --- |
| `GuiApplication::commandInputFormRegistry()` | the table; owned by the application, a sibling of `viewRegistry()` |
| `VisualUserIO::setCommandInputFormRegistry(CommandInputFormRegistry*)` | borrowed; bound by the application that created both, read only while collecting |
| `UserIO::readInputAsync(const CommandInputRequest&)` | appended virtual; default forwards to the three-parameter virtual |
| `CommandManager::canonicalName(const String&) const` | one read of the registration cache, the same family as `commandDescription()`; `nullopt` for a name that resolves to nothing. Not a declaration operation, so 2.19 does not hide it: a host asks the manager, never the grammar. The entry resolves once, so the table is keyed by canonical names only |

## 5. Constraints, requirements and invariants

| # | Constraint |
| --- | --- |
| C16 | A form is a presentation: it answers the call's arguments and nothing else. It declares no kind, default, range or rule; it does not validate beyond a blank required field; it does not mutate a document, dispatch, or report an outcome. Every value it sends is one the user saw in the form — an omitted parameter stays absent and is supplied by the declaration's default or the command's own rule. The collector creates and destroys it for one read; it never deletes itself. A form may receive an empty target (the console dispatcher resolves none); it then answers null or presents only what needs none. |
| C17 | The input-form table is GUI-only and application-thread-only, is keyed by the canonical command name, and refuses a duplicate. It is host data, not an operation on a declaration (2.19). A headless host has no table; the console never consults one. |
| C18 | The request borrows its declaration: the caller keeps it alive until the returned task completes, and a form copies what it keeps. |

| # | Requirement |
| --- | --- |
| R14 | A form is optional. Every command still runs from the declaration alone in the console, the CLI and the programmatic entries, and a command with no form keeps the generated form. |
| R15 | A plugin removes every form it registered in `unload()`, before its library goes away; the framework does not track owners. |
| R16 | A form receives the dispatch target, never "the current document at show time"; a command's target stays the one the dispatch resolved. |

| # | Invariant |
| --- | --- |
| N8 | One read, one form, one answer. A second read while one is open is refused before a form exists; cancellation and shutdown answer nothing. |
| N9 | The dispatcher's validator is the only judge of a call, whatever produced its arguments. |

## 6. Caveats and traps

### 6.1 A form that re-implements a command rule

- How it fails: the form computes "the parent is the selected link, else the base" itself and sends it explicitly; a later change to the command's fallback leaves two answers, and a script and a click disagree.
- How to detect it: the form's code names a rule the command documents; the command has the same branch.
- How to prevent it: the form's initial row names the rule and sends nothing; the command's rule runs (2.6).

### 6.2 A factory that outlives its plugin

- How it fails: a plugin is unloaded without `unregisterForm()`, the table keeps a `std::function` whose code is gone, and the next click jumps into an unmapped page.
- How to detect it: `hasForm()` still answers after `unload()`; a test unloads and asks.
- How to prevent it: `unload()` removes every row (R15); the test registers, unloads and requires `hasForm()` to be false.

### 6.3 A form parented to a widget that dies first

- How it fails: the product parents its dialog to a panel or a window that is destroyed while the read waits; Qt destroys the wrapper with it and the answer never arrives.
- How to detect it: the read never completes after the owner closes; `hasPendingInput()` stays true.
- How to prevent it: the form is parentless and owned by the collector, the same rule the generated dialog already follows (2.5).

### 6.4 A request's declaration used after the read

- How it fails: the form stores the `std::span` instead of copying the sets, and reads freed memory when it rebuilds its rows later.
- How to detect it: a form that rebuilds on a set change after the collector returned; a sanitizer build catches it.
- How to prevent it: copy at construction (C18).

### 6.5 A form that supplies what it never showed

- How it fails: the form computes a value itself (the selected link as the parent, an axis it reasoned about) and sends `--parent <x>`; the user never saw the choice, the CLI cannot reproduce the call, and a later change to the command's rule leaves two answers.
- How to detect it: the form's code calls `CommandArguments` construction on values no row displays; the canonical record names a parameter the request's `sets` no form field carried.
- How to prevent it: an absent parameter is sent as absent (C16); the form's row may NAME the rule in its placeholder and prefill a choice the user CAN change, which is the difference between presenting a default and inventing one.

## 7. Rejected options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | The command opens its own window in `execute()` | The command must run headless (CLI, scripts, tests), so a widget in it breaks the layering (`G2`); the entry already asked the declaration, so the user would meet two forms (`G1`); the window would bypass the interaction slot, cancellation and shutdown (`G10`). | none |
| D2 | Dynamic `choices` on `CommandParameter` | The declaration is the process-lifetime grammar that the CLI, help and completion read; a list that depends on the open document makes that grammar stateful and the CLI unable to answer it (`G1`, `G4`). | none |
| D3 | A product `UserIO` subclass carrying the forms | `UserIO` is the host's input channel, not a per-product type; the application creates it, so a product would have to replace the shell to reach it, and two products could not coexist (`G5`, `G7`). | none |
| D4 | A form registered per document type as well as per command | The form already receives the target and can branch; a second key would be a second lookup rule with no consumer (`G8`). | none |
| D5 | A form that validates its own fields | A second refusal path with its own wording, and a rule the declaration already states; the one validator is what makes a click and a script agree (`G1`, `G4`). | none |

## 8. Tests and acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T19 | A registered form replaces the generated one and its answer reaches the command; a form is asked for a command with an empty declaration; a factory answering null or throwing falls back; unregistering restores the generated form; cancel and shutdown answer nothing; a second read is refused while a form is open; the form observes the dispatch target's document; a plugin that unloads leaves no row | GUI suite (`test_gui`), new `CommandInputFormsTest`; `robotstudio` case for `add_link`; CLI regression: `add_link` runs from the declaration |

## 9. Status and evolution

### 9.1 Conversion map

When this lands, its content folds into `../design/appfw-command-arguments.md` as stated there, so one fact keeps one home:

| Here | There |
| --- | --- |
| 2.1-2.8 | §2.21 (the request and the target) and §2.22 (the form and the table); 2.7 and the `unload()` rule join §2.22's boundary |
| F1-F6 | F17, with `add_link` as the worked consumer |
| C16-C18, R14-R16, N8-N9 | §5, renumbered by the target page |
| 6.1-6.5 | §6, renumbered by the target page |
| D1-D5 | §7, renumbered by the target page |
| T19 | §8, renumbered by the target page |
| 2.11's boundary and C9 | restated: the GUI item asks where the command declares parameters **or a form is registered** |
| F12's matrix row and F16's behaviour | the GUI item's prompting reads "through the registered or generated form", and F16 points at F17 for a registered one |

The numbering follows the page as it stands after 2.17-2.20; the grammar batch took the numbers this page first reserved, which is why the map names 2.21-2.22.

The product page changes with it: `../design/robotstudio.md` §2.12's boundary ("no per-command dialog; the declared parameter set is the only form") becomes "the declaration is the only grammar; `add_link` registers a form", and its 3.15 states the form's behaviour.

### 9.2 ABI

The grammar and availability batch (2.19, 2.20) changed no layout and stated so; this batch is the next revision — **29u** while `Plugin.hpp` states 28u — because two layouts move: the `UserIO` vtable grows by one appended virtual, and `CommandParameterDialog` gains `CommandInputForm` as its base, which changes its vtable and layout. Every plugin is rebuilt before it loads. `CommandInputRequest`, `CommandInputForm` and `CommandInputFormRegistry` are new SDK types. `GuiApplication` gains a non-virtual accessor and a private data member; `CommandManager` gains a non-virtual method, neither of which changes a layout a plugin compiles.

### 9.3 Open questions

- Whether `create_device` should keep pre-creating the base link, which is what keeps "the first link" out of the form's reach (F6 caveat). That is a `robotstudio` decision, not a framework one.
- The generated form is created per read in this design (one lifecycle rule for both kinds); if reuse is ever wanted, it has to be one rule that covers both, not an optimisation of one kind.

## 10. References

### 10.1 Code

- `CommandInputRequest.hpp` (new: the request record and its two includes)
- `UserIO.hpp`, `UserIO.cpp` (the collector and its default)
- `VisualUserIO.hpp`, `VisualUserIO.cpp` (the slot, the generated form, cancellation)
- `gui/CommandInputForm.hpp`, `gui/CommandInputFormRegistry.hpp` (new: the form base and the host table)
- `CommandParameterDialog.hpp`, `CommandParameterDialog.cpp` (the generated form, its rows and its filler)
- `CommandTarget.hpp`, `CommandTarget.cpp` (the GUI entry)
- `CommandManager.hpp`, `CommandManager.cpp` (the declaration cache, dispatch, the console prompt, the canonical-name read)
- `GuiApplication.hpp`, `GuiApplication.cpp` (the host tables; `createUserIO()` binds the form table)
- `CommandDeclaration.hpp`, `CommandAvailability.hpp`, `CommandGrammar.hpp` (the boundary this page builds on: 2.18-2.20)
- `AddLinkCommand.cpp`, `DeviceEdit.cpp`, `DeviceKinds.hpp`, `Device.cpp` (the consumer and its rules)

### 10.2 Documents and ADRs

- `../design/appfw-command-arguments.md` §2.11, §2.15, 2.18-2.20, §9.2, T18
- `../design/appfw-userio.md` §2.3 (the interaction slot)
- `../design/appfw-command-binding.md` §2.10 (no window collection)
- `../design/robotstudio.md` §2.12, 3.15
- `../backlog/appfw-command-arguments.md` T19
