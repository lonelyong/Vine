# Document-format read parameters

> **Status**: current (landed 2026-12-27 in appfw plugin ABI 57u; extends `appfw-document-model.md` 2.12)
> **Last verified**: 2026-12-27
> **Scope**: how one document format declares the parameters a read may be told, how runtime defaults are supplied and snapshotted, how the framework's open flow collects and validates them, and how canonical values reach the worker read callback. It excludes command-argument grammar itself (`appfw-command-arguments.md`), product config policy and display semantics (`brepstudio.md` 2.11), and custom product input forms.
> **Sources**: `DocumentManager.hpp`, `DocumentFormatTest.cpp`, `OpenDocumentCommand.cpp`, `OpenDocumentForm.cpp`, `CommandGrammar.cpp`, `UserIO.hpp`, `CommandInputRequest.hpp`, `CommandParameterDialog.hpp`.
> **Backlog**: none (trigger-gated follow-ups are in 9.2).

## 1. Overview

### 1.1 Problem and background

Without per-open read parameters, a format's `read` callback receives only `DocumentSource` and `ProgressRange`. A
format whose read result depends on per-open choices - BrepStudio's display tessellation uses `deflection` and
`angle` - needs a place to declare those choices, a way to seed a prompt from the product's current configuration,
and a value carrier to pass the chosen values to the worker read.

Three shortcuts are wrong:

- Putting product names such as `--deflection` / `--angle` into the shell's `open_document` declaration puts product
  vocabulary into a generic command and cannot express per-format parameters.
- A product-owned second open command duplicates the file picker, source/format resolution, worker read, progress,
  cancellation, origin record and recent-document flow; the formats are the one open door (`appfw-document-model.md`
  2.12).
- Prompting inside the format's `read` callback runs on a worker thread, has no `UserIO` and breaks headless and
  console calls; a post-open re-tessellation first computes the wrong precision, then computes it again.

The framework already owns one parameter vocabulary (`CommandParameter`, `CommandParameterSet`), one invocation
validator (`validateInvocation`: token grammar and typed `checkArguments` share it), one interaction slot
(`UserIO::readInputAsync`) and one generated form
(`gui::CommandParameterDialog`). Read parameters should reuse them rather than invent a parallel option model and
dialog builder.

### 1.2 Goals

- A format declares the parameters one read may be told in the existing command-parameter vocabulary, validated with
  the existing declaration rule at `registerFormat()`.
- Defaults are runtime values: an optional product provider reads current configuration at open time, while the
  declaration itself stays fixed registration data.
- The interactive `open_document` path asks for the format's read parameters after the file and format are resolved,
  through the generated parameter form, pre-filled with the current defaults; cancelling cancels the open.
- Non-interactive opens, programmatic opens and reloaders use defaults (or explicitly supplied values) without a
  prompt, through the same validator and the same canonical value carrier.
- The worker `read` callback is a pure function of source, canonical read values and progress; it never prompts, reads
  configuration or sees a manager/document.
- One preparation snapshot per open ties the values shown in the dialog to the values the read receives.

### 1.3 Non-goals

- No product-specific parameter names, labels or defaults in appfw or `app_shell`; the framework handles only the
  generic declaration/collection/carrier mechanism.
- No custom input form hook for read parameters in this batch: the generated `CommandParameterDialog` is sufficient
  for the first consumer (BrepStudio). A custom form is backlog when a concrete need appears.
- No command-line/script flags for read parameters; a programmatic caller supplies values through the manager's
  explicit open overload. Scripting parameters return through the command-argument backlog when a scripting front end
  needs them.
- No framework config storage, persistence or "remember as default" policy; defaults belong to the product.
- No change to `open_document`'s declared parameter grammar or to `CommandParameterDialog`'s widget model.
- No change to document snapshots/undo for read parameters; the document payload owns any value that outlives the
  open.

### 1.4 One-paragraph conclusion

**A document format optionally declares a static `CommandParameterSet` of read parameters and a runtime defaults
provider; `registerFormat()` validates the declaration, and one app-thread preparation per open validates the
provider's values and overlays them as the effective defaults; the interactive `open_document` entry collects the
effective declaration through `UserIO::readInputAsync()` (the generated form, no product form), resolves the answer
with the same invocation validator into canonical `CommandArguments` (accepting the prompt's token form and typed
values through one rule), and passes that value to the worker `read`;
non-interactive and programmatic opens use the same preparation snapshot and resolver with no prompt, and the format
never knows who asked or how.**

```mermaid
flowchart LR
    F["DocumentFormatRegistration<br/>read_parameters + read_defaults + read"] --> R["DocumentManager::readerFor*<br/>DocumentFormatReader"]
    R --> P["prepareReadParameters(reader)<br/>app thread, one snapshot"]
    P -->|"non-interactive / programmatic"| V["resolveReadValues(prepared, supplied)<br/>validateInvocation -> canonical CommandArguments"]
    P -->|"interactive open_document"| U["UserIO::readInputAsync<br/>generated CommandParameterDialog"]
    U -->|"accepted"| V
    U -->|"cancelled"| X["Cancelled: no document"]
    V --> W["worker: format.read(source, values, progress)"]
    W --> D["openFormatPayload(reader, source, payload)"]
```

## 2. Design Points

### 2.1 A format declares what one read may be told (G1, G4, G6, G13)

- **What**: `DocumentFormatRegistration` gains an optional `read_parameters` (`CommandParameterSet`) declared beside
  its `read` callback. It uses the existing `CommandParameter` field set - `name`, `kind`, `required`,
  `default_value`, `label`, `description`, constraints - so syntax, typed conversion, constraint phrases and prompt
  widgets stay the command-argument vocabulary. The declaration is a single set (no discriminant) and is validated
  at `registerFormat()` with the same `declarationProblem()` rule command declarations use; an invalid table refuses
  the registration. `DocumentFormatInfo` does not expose it (no listing consumer).
- **Why**: `G1` one parameter vocabulary and one validator for commands, document creation and format reads; `G4`
  the format states its own accepted values, names, constraints and labels; `G6` the generated prompt shows the same
  rules dispatch would enforce; `G13` the declaration belongs to the format that reads the bytes and the framework
  never names a product parameter.
- **Boundary**: the declaration states grammar and prompt data only; it does not draw a UI, validate a callback or
  store product configuration. The full parameter table is fixed at registration, except the runtime default values
  supplied through 2.2.

### 2.2 Defaults are runtime values, and grammar is static (G1, G4, G14)

- **What**: `DocumentFormatRegistration` also gains an optional `read_defaults` provider:
  `std::function<CommandArguments()>`, evaluated on the application thread when an open begins, returning typed
  values for declared read parameters (tokens empty, values via `CommandArguments::fromValues`). The effective
  declaration is a copy of `read_parameters` whose `default_value` for each supplied name is replaced by the
  provider's value; parameters the provider does not name keep their static declaration default. The provider's
  typed values go through the framework's one typed-value validator (`checkArguments`) against a copy of the
  declaration with required flags relaxed, so an omitted required parameter still waits for resolution while every
  supplied name, kind and constraint is checked by the same rule; a provider value for a required parameter is
  refused (a required parameter cannot have a default), as is a token carrier. A `read_defaults` provider without a
  non-empty `read_parameters` is refused at registration.
- **Why**: `G14` the grammar (kinds, constraints, labels) is fixed registration data with a process lifetime, while a
  config-backed default value is run-time state whose lifetime is one open; `G1` one declaration owns the grammar and
  one merge rule owns effective defaults; `G4` a corrupt provider result cannot silently become a value or disappear.
  `G8` is paid by building no config bridge in appfw: the product provider is the only place that reads its
  `ConfigManager`.
- **Boundary**: the provider runs once per open preparation snapshot (2.3) and never runs on a worker; it must be
  cheap, must not mutate the document or prompt, and must leave invalid external configuration to product fallback
  logic before returning values. The declaration's static `default_value` remains the fallback when no provider is
  registered or a name is omitted.

### 2.3 One preparation snapshot feeds prompt and read (G1, G4, G11)

- **What**: the document model exposes a preparation step and a resolution step, both on the application thread:
  - `DocumentManager::prepareReadParameters(reader)` calls the defaults provider once, checks every returned value
    against its declaration with `checkArguments()` on a required-relaxed copy (missing required parameters are left
    for resolution), and returns a `DocumentReadPreparation` value whose `declaration` carries the effective
    declaration with resolved defaults, or a refusal `problem`. A format with no `read_parameters` yields an empty
    declaration and no problem.
  - `DocumentManager::resolveReadValues(prepared, supplied)` validates `supplied` against `prepared.declaration`
    with the framework's one invocation validator (its token grammar when the carrier holds tokens, as a prompt or
    console answer does, and `checkArguments` when it holds typed values, as a programmatic or reload caller does),
    fills defaults, reports missing required parameters and returns a `DocumentReadResolution` whose `values` are
    canonical typed `CommandArguments` (or a refusal `problem`).
  - `DocumentFormatRegistration::read` changes to
    `std::unique_ptr<Object>(const DocumentSource&, const CommandArguments& read_values, ProgressRange)`. The
    `read_values` argument is the canonical value produced by resolution; a format with no read parameters receives
    an empty record.
- **Why**: `G1` one snapshot means the values shown in the dialog are exactly the values the read receives; the read
  callback never re-reads configuration (`G11` a failure is located at preparation, not after the worker starts); `G4`
  the worker receives typed, validated values rather than re-parsing or guessing; `G10` the value carrier is a small
  immutable value and the prompt/validation work stays off the worker.
- **Boundary**: `prepareReadParameters`/`resolveReadValues` never show UI and never touch the open set. `read` stays
  worker-safe and touches no manager, document, config or `UserIO`; a file read's success/failure contract is
  unchanged. A provider exception or invalid provider value is reported as a preparation problem (refused open),
  never as a crash; a required parameter left unsupplied by the provider is a resolution-time missing-parameter
  refusal, not a preparation failure.

### 2.4 The open command asks; the manager and format do not (G2, G4, G6, G10)

- **What**: after `open_document` resolves the source and the readable format (existing ladder in
  `appfw-document-model.md` 2.12), it calls `prepareReadParameters(reader)`. If the format declares parameters and
  the host is interactive (`UserIO::isInteractive()`), the command marks progress waiting and asks through the one
  collection seam `UserIO::readInputAsync()`, carrying a `CommandInputRequest` whose `sets` hold the prepared
  declaration, whose title is the shell's translated "Open options" title (naming the chosen file), and whose
  `command` is empty so the input-form registry does not re-select the shell's `OpenDocumentForm` (registered under
  `open_document`). The GUI host falls back to the generated `gui::CommandParameterDialog`; the console host prompts
  item by item through the base `UserIO` implementation. Cancelling the prompt returns `CommandStatus::Cancelled`
  and installs nothing. The answer (or an empty record when no prompt ran) goes through `resolveReadValues()`; the
  canonical values go to the worker read. Labels and descriptions come from the format's declaration; the shell
  owns only its title.
- **Why**: `G2` prompting is the command entry's responsibility, not the manager's or the worker read's; `G4` the
  command reports cancellation and refusals truthfully; `G6` GUI and console ask the same prepared declaration through
  the same seam; `G10` no bespoke dialog widget is created per product.
- **Boundary**: `open_document`'s declared parameters stay `type`/`input`/`format`; no product name enters the shell
  declaration. A format with no `read_parameters` has no extra conversation and no behavioral change. This rule
  applies to every interactive open through the command, including a Recent-page row or a launched file (both
  dispatch `open_document`); a programmatic caller that wants to skip the question uses `openFormat()` (2.5).

### 2.5 Prompting is per entry; programmatic opens and reloaders are silent (G4, G6, G10)

- **What**: `DocumentManager::openFormat(type_id, format, source, progress)` prepares the format's defaults and
  resolves an empty supplied record, so format reads with optional defaults work headlessly without a prompt; the
  added overload
  `openFormat(type_id, format, source, const CommandArguments& supplied_read_values, progress)` resolves explicit
  values through the same `prepareReadParameters()`/`resolveReadValues()` funnel. A product reload command does not
  prompt: it builds the supplied values from the document's own stored read state (BrepStudio: the document's
  `TessellationOptions`), resolves them through the same funnel and calls `reader.read`. `DocumentFormatReader`
  carries `read_parameters`, `read_defaults` and the `read` callback it was built from; its `read` consumes canonical
  values and callers that skip validation do so at their own contract risk.
- **Why**: `G4` a programmatic call must not block on a terminal or dialog and a reload must reproduce the document's
  own state; `G6` every entry goes through the same validator and carrier; `G10` headless tests and CLI paths need no
  UI to open a format with read parameters. This mirrors the prompting rule of `appfw-command-arguments.md` 2.5/2.11:
  prompting belongs to the entry, not the process.
- **Boundary**: `DocumentManager` never prompts; a format's `read` never receives raw prompt text or tokens. No
  scripted per-open override exists in this batch (`G8`); the explicit `openFormat` overload is the programmatic
  door.

### 2.6 The document owns what outlives the open (G1, G13, G14)

- **What**: read parameters are an input to one read. If the resulting document needs a choice later (BrepStudio's
  edit re-tessellation and reload need the same deflection/angle), the format's payload carries the chosen values and
  the document type stores them; the framework stores no read values on `Document` and does not replay them. The
  product reload path supplies those stored values through 2.5; it does not re-read config or re-prompt.
- **Why**: `G14` a value whose lifetime is the document belongs to the document type's payload/document, not to the
  framework's open request; `G13` the framework carries no content type; `G1` one stored value drives edit, reload
  and any later product query while config only seeds the next open.
- **Boundary**: `Document` gains no product field and no generic "last read options" bag; a payload without the field
  remains valid for a format whose read has no parameters.

### 2.7 The prompt sits after format resolution and before the read, like a neutral-format import step (G3, G4, G8)

- **What**: the read-parameter prompt is placed between choosing the file/resolving its format and starting the
  worker read; it never precedes the file picker and never follows the read. It appears only for formats that declare
  read parameters and only in an interactive entry; formats without parameters open exactly as before. The
  interaction is the common CAD/DCC neutral-format import pattern: pick the file, confirm the format's options
  pre-filled from the product's settings (one click accepts the defaults), then convert/read. Native formats in
  those products generally open without such a prompt; the precedent supports a pre-conversion options step for
  formats whose read has choices, not a mandatory dialog for every open.
- **Why**: `G3` asking before the file is chosen would guess the format and show fields that may not apply; asking
  after the read would pay the expensive tessellation twice and briefly show a document with wrong precision; `G4`
  the prompt names the chosen file and its declarations, and accepting unchanged values is a real, predictable
  choice; `G8` the dialog is opt-in by format declaration, with no extra "remember" preference built on speculation.
- **Boundary**: this is UX precedent, not a requirement to prompt everywhere: only declared read parameters, only
  interactive command entries, never `openFormat()`/reload/headless tests. No opt-out or remember-as-default key is
  added in this batch; the dialog prefills from product configuration and acceptance applies to this open only.
  Should users report repeated-prompt friction, a product-owned config opt-out is the trigger-gated follow-up
  (9.2), not a framework feature.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Format read-parameter declaration and runtime defaults | `DocumentFormatRegistration::read_parameters` / `read_defaults`, registration validation, provider validation and effective-default overlay | landed |
| F2 | Preparation and canonical read values | `DocumentReadPreparation` / `DocumentReadResolution` values, `DocumentManager::prepareReadParameters` / `resolveReadValues`, read callback accepts canonical `CommandArguments` | landed |
| F3 | Interactive open prompt | `open_document` asks the prepared declaration through `UserIO::readInputAsync()` (generated dialog), cancels cleanly, passes canonical values to the worker reader | landed |
| F4 | Silent programmatic and reloader paths | `openFormat()` uses defaults or explicit values without prompting; reloaders supply the document's stored values through the same funnel | landed |

### 3.2 F1 Format read-parameter declaration and runtime defaults

- **Behaviour**: `DocumentFormatRegistration` carries `CommandParameterSet read_parameters` and optional
  `std::function<CommandArguments()> read_defaults`. `registerFormat()` validates a non-empty declaration with the
  framework's one declaration rule and refuses a `read_defaults` provider with no declaration; an empty declaration
  with no provider is the existing format shape. At open preparation, the provider runs on the application thread
  and must return typed values no tokens; `checkArguments()` checks them against a required-relaxed copy of the
  declaration (name, kind, constraint, duplicates) and valid values are overlaid as `default_value` on the prepared
  declaration, while a provider value for a required parameter is refused; an invalid provider result refuses the
  open with the validator's sentence, while an omitted required parameter is not a preparation error (resolution
  reports it if still missing). The static declaration defaults remain for names the provider omits.
  `DocumentFormatReader` carries all three pieces (`read_parameters`, `read_defaults` and `read`).
- **Constraints** (C1, C2): declaration is static registration data; provider is an application-thread pure value
  supplier and cannot add names, change constraints or hide a bad value; one declaration set, no discriminant.
- **Requirements** (R1, R2): malformed declaration and provider-without-declaration refuse registration; provider
  values fit the declaration or preparation refuses with a sentence; missing required parameters are reported by
  resolution; `read` accepts canonical values and an empty record when the format has none.
- **Acceptance** (T1, T2): `DocumentFormatTest.ReadParametersMustBeWellFormedAndReadDefaultsNeedParameters`,
  `DocumentFormatTest.ReadDefaultsAreValidatedAndOverlayDeclarationDefaults`.
- **Caveats** (N1, N2): the provider must be cheap and application-thread only; product config validation/fallback
  belongs in the provider (BrepStudio falls back an invalid stored value to the tessellation defaults), so a product
  bug in the provider is a refusal rather than a silent fallback.

### 3.3 F2 Preparation and canonical read values

- **Behaviour**: `prepareReadParameters(reader)` returns `DocumentReadPreparation { CommandParameterSet declaration;
  String problem; }`: `declaration` is the effective declaration with resolved defaults (empty when the format
  declares none), `problem` is non-empty on a provider/declaration failure. `resolveReadValues(prepared, supplied)`
  returns `DocumentReadResolution { CommandArguments values; String problem; }` by running the one invocation validator
  over `prepared.declaration` and `supplied` (tokens from the prompt/console or typed values from callers), filling
  defaults, reporting missing required parameters and producing canonical typed values. An omitted optional
  parameter without any default stays absent in `values`; a missing required parameter refuses with the validator's
  sentence. `DocumentFormatReader::read` receives `(source, values, progress)`.
- **Constraints** (C3, C4): no UI, no manager/document state, no re-read of config in the resolution or read steps; the
  worker receives only immutable canonical values; one valid value carrier across entries.
- **Requirements** (R3, R4): preparation checks provider values without a completeness requirement; resolution
  validates supplied values and required completeness with the command validator, fills defaults and yields
  canonical values; read gets validated typed values and no parsing.
- **Acceptance** (T3): `DocumentFormatTest.ResolveReadValuesFillsDefaultsAndRefusesBadInput`.
- **Caveats** (N3): a format must not re-read `ConfigManager` or a provider in `read`; that would be a second default
  answer after the prompt snapshot and is a defect (see 6.2).

### 3.4 F3 Interactive open prompt

- **Behaviour**: `open_document` resolves source and reader as today, calls `prepareReadParameters(reader)`, refuses
  a non-empty `problem`, and when the prepared declaration is non-empty and `UserIO::isInteractive()` asks through
  `UserIO::readInputAsync()` with the declaration as `sets`, a shell-translated title naming the file, an empty
  `command` (so no command form row is consulted) and empty `target`; progress is `waiting()` during the prompt. The
  GUI uses the generated `CommandParameterDialog` (one row per parameter, pre-filled from defaults, kind-specific
  widgets with declared numeric intervals); the console prompts through the base seam. `nullopt` from the read (user
  cancel, busy slot, no form host) returns `CommandStatus::Cancelled` without reading or installing. The answer goes
  through `resolveReadValues()`; a refusal returns a failed result with its sentence; canonical values pass to the
  worker read and existing `openFormatPayload()` install. A format with no read parameters skips the second prompt.
- **Constraints** (C5, C6): no new command, no product open flow, no product-specific widget; the shell names no
  product parameter; only formats with a declared parameter set ask; prompt errors surface as `Failed` with the
  validator's sentence; cancellation leaves `current()` and the open set unchanged.
- **Requirements** (R5, R6): prompt happens after file/format resolution and before the worker hop; progress shows no
  working bar while waiting; the generated form pre-fills resolved defaults and its values are the exact ones
  resolved; interactive Recent/launch rows and console prompts ask through the same command path.
- **Acceptance** (T4, T5, T6): `OpenDocumentTest.ReadParametersArePromptedAfterFileSelectionAndCancelledCleanly`,
  `OpenDocumentTest.NonInteractiveOpenUsesReadDefaultsWithoutPrompting` (the input-supplied path in the first case is
  the Recent/launch command path).
- **Caveats** (N4, N5): a `CommandInputRequest.command` equal to `open_document` would re-open the file picker form
  instead of the parameter dialog; empty `command` is intentional. Two modeless dialogs are sequential (file picker
  closes before the parameter form is shown) through the one interaction slot.

### 3.5 F4 Silent programmatic and reloader paths

- **Behaviour**: `openFormat(type_id, format, source, progress)` prepares and resolves an empty supplied record
  (defaults only); `openFormat(type_id, format, source, supplied_read_values, progress)` resolves explicit supplied
  values through the same prepared declaration; both log a refusal reason and return null on invalid/missing values.
  A product reload command prepares the reader, builds supplied values from its document's stored read state,
  resolves through the same funnel (or refuses with the sentence) and calls the reader's `read` on a worker without
  any prompt. `openFormatPayload()` is unchanged; it installs the payload the worker read returned.
- **Constraints** (C7): no prompting, no UI dependency, no manager lock held while reading; explicit overload and
  defaults share one validator and one failure reporting convention.
- **Requirements** (R7): defaults-only open works for optional-default formats with no UI; explicit values are
  validated the same way as a dialog answer; a reloader never changes document read state, config or prompt.
- **Acceptance** (T7, T8): `DocumentFormatTest.OpenFormatUsesReadDefaultsAndExplicitOverloadValidates`,
  `BrepStudioTest.ConfigDefaultsReachPreparedReadParametersAndReloadKeepsDocumentOptions`.
- **Caveats** (N6): an optional parameter with no default and no supplied value stays absent; the format's read must
  handle that absence rather than inventing a value (`G4`).

## 4. Public Interface

### 4.1 Document model

| Interface | Contract | Note |
| --- | --- | --- |
| `DocumentFormatRegistration` | adds `CommandParameterSet read_parameters`, `std::function<CommandArguments()> read_defaults`, and changes `read` to `std::unique_ptr<vn::Object>(const DocumentSource&, const CommandArguments& read_values, vn::progress::ProgressRange)`; worker-safe `read`, app-thread `read_defaults` | declared next to the format's codec; validated by `registerFormat()`; design 2.1-2.3 |
| `DocumentFormatReader` | carries `type_id`, `name`, the declaration, the defaults provider and `read` | returned by `readerForFormat()`/`readerForExtension()`; `read` consumes canonical values from resolution; full signature remains in `DocumentManager.hpp` |
| `DocumentReadPreparation` | `{ CommandParameterSet declaration; String problem; }`: effective declaration with resolved defaults, empty when the format declares none, `problem` non-empty on refusal | application-thread preparation value (`F2`) | <!-- drift-ok --> |
| `DocumentReadResolution` | `{ CommandArguments values; String problem; }`: canonical typed values or a refusal sentence | produced by resolution (`F2`) | <!-- drift-ok --> |
| `DocumentManager::prepareReadParameters` | `DocumentReadPreparation prepareReadParameters(const DocumentFormatReader&) const`: calls the provider once, validates with `checkArguments()` and overlays defaults | application thread; never prompts (`F2`) | <!-- drift-ok --> |
| `DocumentManager::resolveReadValues` | `DocumentReadResolution resolveReadValues(const DocumentReadPreparation&, const CommandArguments& supplied) const`: validates the supplied token or typed carrier through one invocation validator and fills defaults | application thread; pure over the prepared declaration (`F2`) | <!-- drift-ok --> |
| `DocumentManager::openFormat` | default overload prepares/resolves defaults and runs read; added overload takes explicit `const CommandArguments& supplied_read_values` before `ProgressRange` | no prompt; explicit values validated through the same funnel (`F4`) | <!-- drift-ok --> |
| `DocumentManager::registerFormat` | refuses a malformed `read_parameters` declaration and a `read_defaults` provider without a non-empty declaration | existing registration refusals remain (`F1`) |
| `UserIO::readInputAsync` | unchanged seam used with a `CommandInputRequest` whose `sets` hold the prepared declaration and whose `command` is empty | GUI falls back to `CommandParameterDialog`; console prompts item by item (`F3`) |
| `CommandParameterDialog` | unchanged generated form: pre-fills declaration defaults, shows kind widgets and declared intervals | no product subclass required (`F3`) |
| `CommandInputRequest` | borrows its `sets`; empty `command` bypasses the command input-form table | used by the open command for read parameters (`F3`) |

### 4.2 Format implementers

| Interface | Contract | Note |
| --- | --- | --- |
| `read` callbacks | signature `(source, read_values, progress)`; a format with no read parameters ignores the empty record | existing formats add the ignored parameter; behavior unchanged |
| `read_defaults` providers | return typed values for declared names only; read product configuration on the application thread and resolve product fallback policy themselves | invalid provider values refuse the open; never throw from product config reads | <!-- drift-ok -->

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | A format's read parameters are one `CommandParameterSet` declared statically at `registerFormat()`; the declaration is validated with the same rule as command declarations, and a `read_defaults` provider without a non-empty declaration is refused. |
| C2 | `read_defaults` runs on the application thread at most once per open preparation, returns typed values for declared names only (a token carrier is refused), and has every value checked by `checkArguments()` against a required-relaxed copy of the declaration (name, kind, constraint, duplicates); a value for a required parameter is refused because a required parameter cannot have a default; an invalid result refuses the open with a sentence, never silently disappears. A required parameter the provider omits is not a preparation failure; resolution reports it if still missing. |
| C3 | No UI, manager/document state or configuration lookup runs inside `prepareReadParameters()` except the product provider's own config read, or inside `resolveReadValues()` / `read`; the worker `read` receives canonical values only. |
| C4 | `read` receives `(source, canonical read_values, progress)` and an empty record when the format declares no parameters; a readable format keeps its payload-only result contract (`DocumentFormatRegistration` 2.12 of `appfw-document-model.md`). |
| C5 | Only `open_document`'s interactive entry prompts; `DocumentManager::openFormat()`, `openFormatPayload()`, reloaders, tests and CLI/host paths with a non-interactive `UserIO` never prompt; a cancelled prompt cancels the open with no document created or selected. |
| C6 | The prompt uses the existing one collection seam and generated form with the prepared declaration; the shell supplies a title only, product declarations supply labels/descriptions/constraints, and no product parameter name enters `open_document`'s declaration or a second open command. |
| C7 | Open-time values outlive the read only in the format's payload and document type; `Document` carries no generic read-parameter bag and the framework does not replay or persist read values. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | A non-empty read-parameter declaration is well formed at registration; malformed kinds/names/defaults/constraints and a provider without a declaration refuse `registerFormat()`. |
| R2 | Preparation checks provider values with `checkArguments()` on a required-relaxed declaration copy and overlays valid values as effective defaults on the copy; omitted names retain static defaults; a token carrier, required-parameter default, provider exception or non-fitting value yields a non-empty `problem`; an omitted required parameter is left to resolution. |
| R3 | Resolution validates the supplied carrier (tokens or typed values) through the one invocation validator, checks constraints, fills defaults and produces canonical typed values; an omitted optional without a default stays absent; missing required yields the validator's sentence. |
| R4 | `read` receives canonical typed values and never converts tokens or consults defaults; a format with no declaration receives an empty `CommandArguments`. |
| R5 | Interactive `open_document` prepares after source/reader resolution, waits with progress waiting during the prompt, resolves the answer, and only then hands canonical values to the worker read; cancel or a resolution refusal leaves documents, `current()` and UI unchanged. |
| R6 | The generated dialog shows the effective declaration's fields pre-filled with resolved defaults and declared numeric intervals; its answer resolves to the same canonical values; console prompts the same set; Recent and launched opens go through the same command path. |
| R7 | `openFormat()` defaults-only and explicit overloads share preparation/resolution and never prompt; reloaders resolve their document's supplied values through the same funnel and call `read` without prompt or config change. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | For one open, the declaration snapshot used by the prompt and the declaration used by resolution are the same value; defaults shown are the values filled when the user accepts unchanged fields, even if config changes while the dialog is open. |
| N2 | A malformed declaration/provider result cannot be stored or passed as a read value: registration or preparation refuses it with a sentence. |
| N3 | `read` never prompts, never reads product configuration and never touches manager/document state; only the application thread prepares/resolves and only the worker reads. |
| N4 | A `CommandInputRequest` with empty `command` presents the generated form; a request naming `open_document` would invoke the shell's file picker and is never built for read parameters. |
| N5 | An optional parameter with no supplied value and no default is absent from canonical values; no empty string, zero or fabricated default stands in for it. |
| N6 | The framework carries no product parameter vocabulary: `open_document` still declares only `type`/`input`/`format`, and `CommandParameterDialog` remains generic. |

## 6. Caveats and Traps

### 6.1 P1 Prompting or reading config inside the format read callback

- **How it fails**: `read` runs on a worker after the open command has already collected the answer; a `UserIO` call
  there has no window, stalls or violates thread affinity, and a config read there sees a value the user did not
  confirm.
- **How to detect it**: a format `read` includes `UserIO`, `ConfigManager`, `QDialog` or a defaults provider call;
  headless/CLI tests hang or refuse.
- **How to prevent it**: `read` takes `(source, canonical read_values, progress)` and nothing else; collect on the
  application thread in `open_document` (2.4) and pass the snapshot value.

### 6.2 P2 Prompt shows config default while read re-reads a newer config

- **How it fails**: the dialog shows deflection `0.5` from config; config changes or is read again after acceptance;
  the document projects with a different value than the user saw.
- **How to detect it**: a format read uses `ConfigManager`/`read_defaults` instead of its `read_values`; an open test
  asserts the read's values equal the resolved values.
- **How to prevent it**: one preparation snapshot per open and `read` consumes canonical values only (`N1`, 2.3).

### 6.3 P3 The prompt reopens the file picker

- **How it fails**: `open_document` asks `UserIO::readInputAsync()` with `command = "open_document"`; the visual host
  resolves the shell's `OpenDocumentForm` row and shows the file picker a second time instead of the parameter form.
- **How to detect it**: choosing a file shows the file dialog again; no parameter fields appear.
- **How to prevent it**: build the request with an empty `command` and the prepared declaration in `sets`; the
  generated `CommandParameterDialog` is the intended fallback (`N4`, 2.4).

### 6.4 P4 A product-specific dialog or open command is added beside the mechanism

- **How it fails**: every product with options writes a Qt dialog and a second open command, duplicating worker,
  progress, format resolution and recent-document behavior; the shell's Open page bypasses one of them.
- **How to detect it**: product code constructing its own option dialog or command that calls `readBrepFile` directly
  to open a document; `open_document` declaration mentioning product names.
- **How to prevent it**: declare the parameters on the format and reuse `readInputAsync()` + the generated form;
  `DocumentManager` stays the only open path (2.4, `appfw-document-model.md` 2.12).

### 6.5 P5 Cancelling the options prompt still opens the document

- **How it fails**: `readInputAsync()` returns `nullopt` for cancel (or busy/no-event-loop refusal) and the command
  treats it as "use defaults", so a cancelled open still reads and selects a document.
- **How to detect it**: an open command test cancelling the prompt observes a new current document.
- **How to prevent it**: `nullopt` returns `CommandStatus::Cancelled` before any worker call or install; only a host
  that never prompts (non-interactive) uses defaults, and that branch is decided before the prompt call (`F3`).

### 6.6 P6 A provider value or config error breaks opening silently

- **How it fails**: a hand-edited config produces `0` deflection; the provider passes it through, preparation
  accepts an out-of-range value, or the open fails with no sentence.
- **How to detect it**: an open with configured invalid value does not name the parameter/constraint; a provider
  returning an unknown name is accepted.
- **How to prevent it**: provider validates/falls back product config; preparation validates provider values with
  the declaration and returns a refusal sentence; `N2` test.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | Put `deflection`/`angle` (or any product option) into `open_document`'s declared parameters or shell form | Leaks product vocabulary into the generic shell, the declaration is static and cannot vary by format, and the file-picker form would grow product fields (`G1`, `G5`, `G13`). | — |
| D2 | Add a product-owned second open command that reads with its own options | Duplicates file picker, format ladder, worker read, progress, cancellation, origin record and recent flow, and creates a second open door beside the formats (`G1`, `G5`, `G9`). | — |
| D3 | Prompt inside the format's `read` callback or run config lookup there | Read runs on a worker with no UI and must stay headless-safe; a config lookup there can disagree with the prompt (`G2`, `G4`, `G10`). | — |
| D4 | A dynamic declaration provider returning the whole `CommandParameterSet` per open | Blurs fixed grammar with run-time defaults, prevents declaration validation at registration and lets labels/constraints drift per open (`G1`, `G4`, `G12`). | — |
| D5 | Let the read callback resolve defaults/config itself after the prompt | Two default answers can disagree; the accepted dialog values must be the ones the read uses (`G1`, `G4`, `G11`). | — |
| D6 | Open with defaults, then show a dialog and re-tessellate the document | Pays double tessellation, exposes a transient wrong-precision document and races view/history state for a value known before the read (`G3`, `G10`, `G11`). | — |
| D7 | Add a BrepStudio-specific `CommandInputForm` or Qt dialog now | The generated parameter dialog already shows declared labels, defaults and intervals; no product-specific widget exists yet (`G7`, `G8`). | — |
| D8 | Add `--option name=value` syntax or read-parameter flags to `open_document` now | No scripting consumer can supply them yet; the explicit `openFormat()` overload covers programmatic callers until a concrete script front end needs parameters (`G8`). | — |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | malformed read-parameter declaration and provider without declaration are refused; a format with no parameters stays unchanged | `DocumentFormatTest.ReadParametersMustBeWellFormedAndReadDefaultsNeedParameters` |
| T2 | provider values overlay static defaults, omitted names keep static defaults, invalid provider results refuse preparation, an omitted required parameter waits for resolution | `DocumentFormatTest.ReadDefaultsAreValidatedAndOverlayDeclarationDefaults` |
| T3 | resolution checks supplied values, fills defaults, preserves absent optional without default, refuses missing required/bad constraint; read receives canonical values | `DocumentFormatTest.ResolveReadValuesFillsDefaultsAndRefusesBadInput` |
| T4 | interactive `open_document` prompts after file/format resolution with the generated form pre-filled from defaults; cancel/refusal opens nothing; accepted values reach the worker read | `OpenDocumentTest.ReadParametersArePromptedAfterFileSelectionAndCancelledCleanly` |
| T5 | non-interactive host opens with defaults without prompting; missing required/default refusal is reported without a prompt | `OpenDocumentTest.NonInteractiveOpenUsesReadDefaultsWithoutPrompting` |
| T6 | an input-supplied interactive open (the Recent/launch command path) uses the same generated form prompt; a format without read parameters opens without a second dialog | `OpenDocumentTest.ReadParametersArePromptedAfterFileSelectionAndCancelledCleanly` (input-supplied source), `OpenDocumentTest.AReadableFormatReachesTheOpenCommandAndSelectsTheDocument` |
| T7 | `openFormat()` defaults-only and explicit overloads use the same preparation/resolution without prompting; explicit bad values return null with the problem logged | `DocumentFormatTest.OpenFormatUsesReadDefaultsAndExplicitOverloadValidates` |
| T8 | BrepStudio reload resolves the document's stored tessellation options (not current config) and does not prompt; config defaults seed the prepared declaration | `BrepStudioTest.ConfigDefaultsReachPreparedReadParametersAndReloadKeepsDocumentOptions`, `BrepStudioTest.DisplayPrecisionConfigFeedsReadParametersAndDocumentOptions` |

## 9. Status and Evolution

### 9.1 Current Status

Landed: `DocumentFormatRegistration` / `DocumentFormatReader` carry read parameters and the runtime defaults provider;
`DocumentManager::prepareReadParameters()` / `resolveReadValues()` own the one preparation snapshot and validator;
`read` callbacks across appfw products take canonical `CommandArguments`; `open_document` prompts interactive read
parameters through the generated `CommandParameterDialog` and silently resolves defaults/refusals elsewhere; and
BrepStudio's display precision uses it end-to-end (BrepStudio 2.11/F9). The tests in §8 cover the mechanism and the
first consumer.

### 9.2 Known Gaps and Backlog

- Custom product forms for read parameters are deliberately not designed yet (`G8`); the generated
  `CommandParameterDialog` covers labels, defaults and numeric intervals. Trigger: a product needs a field widget or
  target-dependent choice the command-parameter vocabulary cannot express.
- Script/CLI flags for per-open read values are not designed (`G8`); the explicit programmatic `openFormat()`
  overload covers callers today. Trigger: a scripting front end must override a format's read parameters.
- A "do not ask again" / remember-as-default preference is not designed (`G8`); the prompt is opt-in by format
  declaration, prefilled from product config and skippable in non-interactive paths, and accepting unchanged is one
  click. Trigger: users opening many files report repeated-prompt friction; then a product-owned opt-out key settles
  it without changing the framework mechanism.
- Per-document changes of read parameters (a "re-tessellate with new precision" command) are outside this mechanism;
  they need their own undo/snapshot design (BrepStudio 2.11 states the boundary).

### 9.3 Compatibility and Migration

Landed as `VN_APPFW_PLUGIN_ABI_VERSION` 57u: `DocumentFormatRegistration` and `DocumentFormatReader` layouts and the
`read` callback signature changed, so every plugin is rebuilt. Existing formats (meshstudio, robotstudio, brepstudio)
add the ignored `const CommandArguments&` parameter to their read lambdas and leave `read_parameters` /
`read_defaults` empty; their behavior is unchanged because a format with no read parameters never prompts and
receives an empty record. `DocumentManager::openFormat()` gains an additive supplied-values overload;
`openFormatPayload()` and the payload/opener contract are unchanged. Product reloaders validate their stored values
through `prepareReadParameters()` / `resolveReadValues()` (BrepStudio uses the document's tessellation options).

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/DocumentManager.hpp` (`DocumentFormatRegistration`, `DocumentFormatReader`,
  `DocumentReadPreparation`, `DocumentReadResolution`, `DocumentManager`)
- `src/fw/appfw/src/DocumentManager.cpp` (preparation, resolution, format open overloads)
- `src/fw/appfw/src/CommandGrammar.cpp` (`validateInvocation`, `checkArguments`, `declarationProblem`)
- `src/fw/appfw/sdk/vine/appfw/UserIO.hpp`, `src/fw/appfw/sdk/vine/appfw/CommandInputRequest.hpp`
- `src/fw/appfw/sdk/vine/appfw/gui/CommandParameterDialog.hpp`
- `src/plugins/app_shell/src/commands/OpenDocumentCommand.cpp`, `src/plugins/app_shell/src/OpenDocumentForm.cpp`
- `tests/test_appfw/DocumentFormatTest.cpp`, `tests/test_gui/OpenDocumentTest.cpp`,
  `tests/test_gui/BrepStudioTest.cpp`

### 10.2 Documents and ADRs

- `appfw-document-model.md` 2.12 (document format registry and open flow)
- `appfw-command-arguments.md` 2.5, 2.11, 2.15, 2.21 (one declaration, prompting entries, generated form, request)
- `appfw-userio.md` (the one interaction slot and prompts)
- `brepstudio.md` 2.11 (the first consumer: config defaults and display tessellation options)
- `../decisions/ADR-2026-12-22-a-document-format-is-a-registered-codec.md`

### 10.3 External Sources

- The parameter declaration/form conventions of existing products (`modify_face`'s declared `distance`,
  `export_mesh`'s declared format/scope parameters).
- Neutral-format import UX in mainstream CAD/DCC tools: NX's STEP/IGES translator dialogs, Blender's import options
  sidebar and Rhino's mesh/import options show a format-options step after file selection and before conversion,
  with defaults taken from preferences; native-file opens generally show no such prompt. This is precedent for
  2.7's ordering and opt-in-by-format rule, not a functional contract of those products.
