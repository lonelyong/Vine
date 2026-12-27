# appfw's parameter value constraints

> **Status**: living (F1–F8 are in the tree; §9.3 records what each batch changed)
> **Last verified**: 2026-12-12
> **Scope**: what a declared command parameter may say about the VALUES it accepts — text length, whole-text pattern, numeric interval — where that fact is checked, where it is rendered, and which rules deliberately stay outside it. The declaration's other facts (kind, required, defaults, choices, `extensions` / `require_existing` / `names_object`) and the argument grammar itself belong to `appfw-command-arguments.md`.
> **Sources**: `CommandDeclaration.hpp`, `CommandGrammar.hpp`, `CommandGrammar.cpp`, `CommandManager.cpp`, `CommandParameterDialog.cpp`, `UserIO.cpp`, `CommandLineToken.hpp`, `ConfigItem.hpp`, `ConfigItem.cpp`, `CliListingText.cpp`, `CliListingJson.cpp`, `MaterialEditSupport.hpp`, `tests/test_appfw/CommandArgumentsTest.cpp`, `tests/test_gui/test_gui.cpp`
> **Backlog**: ../backlog/appfw-command-arguments.md

## 1. Overview

### 1.1 Problem and Background

A declared parameter answers two questions today: **what a token converts to** (`kind`, `choices`) and **what a host offers** (`extensions`, `require_existing`, `names_object`, `label`, `description`). It answers neither "which values are acceptable" nor even "may this value be empty".

Four consequences are visible in the tree.

- **The generated text can name a type, not a domain.** `commandUsageText` renders `--ratio <number>`; the actual contract survives only as prose in `description` ("Fraction of triangles to keep (0-1)"), which nothing checks and no consumer reads structurally.
- **The generated form opens at the whole numeric range.** `CommandParameterDialog` builds an integer row with the full `int` range and a double row with ±`DBL_MAX`, because the declaration has nothing narrower to hand it.
- **Every command restated the same value rule.** `SimplifyCommand.cpp` and the meshstudio convert path each refused `ratio ∉ (0, 1]` with their own sentence, and the `robotstudio` create and rename commands each refused an empty name with `!name.has_value() || name->empty()`. The rules were identical; the sentences, the wording and the exit path were copies - the shape F8 and the `meshstudio` worked case (§2.10) removed.
- **A programmatic call learns the rule too late.** A value rule that is genuinely part of the declaration is discovered after dispatch has already built the command, so the CLI cannot refuse it before the instance exists, and `--help` cannot state it at all (C8).

The framework already owns the vocabulary for exactly these constraints — for *configuration*, not for commands. `ConfigItem` declares `lengthRange()`, `regularExpression()` and `range()`, states its dialect and its grapheme rule, and validates them through typed accessors (`appfw-config.md` F7). A command parameter cannot, although both are declarations cached for the process lifetime and both are read by a generated editor.

### 1.2 Goals

- One declaration per parameter that says both what a token converts to **and** which converted values it accepts.
- One checker for that rule, reached by every entry that converts a value, with no second copy in a command body.
- One phrase describing the admitted values, shared by usage, `--help`, the listing, the CLI report and every refusal sentence.
- A declaration that cannot state a contradiction: an arm that does not belong to its kind, an inverted interval, an uncompilable pattern or a default outside the rule is refused where the declaration enters the process.
- A generated form that narrows its widget from the same fact, without acquiring a grammar of its own.

### 1.3 Non-goals

- **Rules that read the open document** ("the parent must be a link of this definition", "the angle must lie within the joint's limits"). A declaration is registration data cached for the process lifetime (`appfw-command-arguments.md` 2.9); a fact of the open document is not in it, and `D16` already rejected that trade for `choices`.
- **Rules about several parameters at once** (`lower < upper`, "at least one value to change"). A per-parameter table cannot hold them, and expressing them as a callback is `D1`.
- **Constraints on declared outputs.** A produced value is checked against its kind exactly (`appfw-command-arguments.md` 2.13); the producer is the command, so there is no caller to refuse.
- **A `Point3d` box, a path pattern, a `Choice` length.** No consumer; see `D11`, `D12`, `D10`.
- **Availability.** Whether a command may run is `CommandRequirements` / `CommandAvailability` (2.20 of the arguments page), never a value rule.
- **A text pipeline, object parameters, units.** Unchanged, still outside this page and that one.

### 1.4 One-paragraph Conclusion

**A parameter's constraint is a predicate over a value that has already been converted to the parameter's kind: it is declared as closed data on `CommandParameter`, checked by one function at the one funnel every carrier passes (`detail::assembleCall`), refused as `InvalidArguments` in declaration order before the missing-value report, rendered by one phrase that usage and every refusal sentence share, and validated for self-contradiction at registration. It cannot see the document, another parameter or the command; a rule that needs any of those is not a constraint and stays where the work is.**

## 2. Design Points

2.1 **The value domain is DECLARATION data, not a callback**: `CommandParameter` gains one optional `CommandParameterConstraint`, and every consumer that asks "what fits here" reads that value.
Why: three readers ask the same question — dispatch (to refuse), the generated text (usage, help, listing, CLI), and the generated form (to narrow a widget) — and only data can answer all three (`G1`, `G4`). The declaration is cached at registration and read by listings that never instantiate a command (`appfw-command-arguments.md` 2.9), so a closure stored there would point into the declaring plugin's module: 6.12 of that page records the trap and `R15` the lifetime duty, and nothing in the framework could revoke a row it cannot see.
Paying: `G10` — the constraint is carried by value inside every declaration table, so the plugin ABI moves once (§9.3). `G7` — dispatch grows a check that commands used to write; that is the transfer this design intends, and it is one check instead of one per command.
Boundary: the constraint is data the framework executes; a rule that needs code is not entered as code, it stays in the command (§2.10).

2.2 **A constraint is a predicate over converted values — parsing belongs to the kind**: it never sees a token, never parses text, never rewrites or normalizes the value it receives.
Why: `G1` and `G4` — the kind already answers "is this text this type" (`convertToken`, `convertTypedValue`), and a predicate that also parsed would be a second parser with its own dialect. The name says what the answer is: a value either fits the parameter's constraint or is refused with a sentence.
Paying: `G7` — a caller must convert before checking; that is already the order of both entries, so nothing new is asked of them.
Boundary: "fits" is admission, never sanitation. Qt's `QValidator` mutates its input and answers `Intermediate` while a user types; dispatch receives a complete answer, so neither behaviour has a meaning here (`D3`).

2.3 **The constraint is a closed variant keyed by kind, so a contradictory declaration cannot be written**: `std::variant<CommandTextConstraint, CommandNumberInterval>`, with only the arms a kind allows.
Why: the header already carries the hazard in prose ("no two of them may disagree with the value's kind"). A flat set of optional fields multiplies that hazard by the number of constraints and needs a sentinel for "unset" — and `0` is a legitimate minimum length, so the sentinel would be a lie (`G4`). A variant makes `Integer` + `pattern` unrepresentable and keeps the remaining illegal pair (an arm that does not match the kind) to one registration sentence (`G1`, `G12`).
Paying: `G10` — a `std::variant` crosses the plugin boundary; the precedent is `CommandValue`, which already does, so the cost is a layout the ABI batch pays once.
Boundary: `std::optional` around the variant states "no constraint", which is a different fact from "the constraint admits everything" (`N5`); `CommandValue` uses `std::monostate` for the other meaning — "a value is present but empty" — and the two spellings must not be merged.

2.4 **One check, at the funnel, in declaration order, before the missing report**: the check sits in `detail::assembleCall`, after conversion and before defaults are filled.
Why: `assembleCall` is the step both carriers end in (`appfw-command-arguments.md` 2.4), so text tokens, typed values, a child call and a document's creation values reach it through one call (`G1`, `G3`). Declaration order is what makes the refusal independent of how a typed caller happened to order its map (`N3`). Placing it before the missing report is a functional requirement, not style: the interactive entry prompts for what `assembleCall` reports missing, so a value checked afterwards would be refused *after* the user was asked to fill an unrelated parameter — `C5` says a present-but-wrong value is an answer, not a hint.
Paying: `G8` — a value now walks one function call more on a path that already walks the declaration twice.
Boundary: the *converters* do not check it. They answer per word (token entry) or per map entry (typed entry), so a check there would report in caller order and before the `unknown parameter` / `duplicate` facts the validator's sentence order already fixes (`appfw-command-arguments.md` 2.18).

2.5 **One phrase states what a parameter expects, and it is the WHOLE admitted set**: `detail::parameterExpectation(parameter)` returns a noun phrase — `one of mm, cm`, `the value mm`, `number in (0, 1]`, `output file`, `text of at least 1 character`, `text matching ^[A-Z_][A-Z0-9_]*$`.
Why: the same fact is rendered in the usage line (`--ratio <number in (0, 1]>`), the console prompt, the CLI report, the completion cache and the refusal sentence (`parameter --ratio expects number in (0, 1]`); without one renderer each site composes it, and the numbers drift (`G6`, `G12`). `parameterTypeLabel` already returns a noun phrase for exactly this reason, so folding the constraint into it is the repo's existing shape, not a new grammar. A choice's admitted set is its declared spellings, so it belongs in this phrase and nowhere else: the usage line and the console prompt each used to join `(a|b|c)` by hand, and a refusal said `expects choice` — a sentence that names the parameter but not the set (`N6`).
Paying: `G8` — `parameterTypeLabel` stops being a rendering of its own: usage and every refusal read the whole phrase, and only the console prompt reads the kind half, to tell whether the kind is already the whole rule. `parameterUsage` and `UserIO`'s prompt each lose a five-line set join; no public name moves.
Boundary: this is presentation, so it is not part of the declaration's ABI; a description keeps stating intent in a sentence ("Fraction of triangles to keep") and must not repeat the numbers (§6.2). The kind word "choice" survives only as the total function's fallback for a declaration that names no spelling, which registration refuses.

2.6 **Registration refuses a declaration that contradicts itself, including a default outside the rule**: the new rules join `declarationProblem`, beside the existing `C11` checks.
Why: `G11` and `G6` — a declaration is the one artifact that can be wrong before a call exists, and the framework already refuses an unknown name, a required parameter with a default and a `Choice` without choices at exactly this point. Four new self-contradictions are decidable without a value: the arm does not fit the kind, `lower > upper`, an equal pair both excluded, `min_length > max_length`; two need the value but only the declaration's own: an uncompilable pattern, and a default outside the constraint.
Paying: `G7` — an author meets the rule at load time, with the declaration named, instead of at the first call.
Boundary: a *default* is checked here and not at dispatch, because it comes from the declaration and never from the caller — one owner per question (`C11`). A supplied value is checked only at dispatch.

2.7 **A numeric bound is a number of the declaration, not a `CommandValue`**: `CommandNumberBound { double value; bool excluded; }`.
Why: `G14` decides by what a value describes and how long it lives. `CommandValue` is a value a CALL carries — a converted token, a typed input, a produced output; a bound is grammar, fixed at registration. A `CommandValue` bound also admits `String` and `Point3d`, which is the illegal state §2.3 exists to remove, and it carries a heap string arm into a struct that is copied with every declaration table (`G10`). An earlier draft of this page used `CommandValue` for exactly the surface symmetry with `default_value`; that symmetry compares the wrong two things. `int` is exact in `double`, and the one place the distinction matters — an `Integer` parameter with a fractional bound — is a registration sentence (§2.6), not a runtime case.
Paying: `G4` — the bound's *type* no longer says "of the parameter's kind", so registration checks integrality for `Integer`; the alternative, `std::variant<int, double>`, was rejected because it buys that one sentence at the price of an authoring rule (a `Double` bound would need `0.0`, or a widening rule of its own).
Boundary: the rendered spelling of a bound is the value spelling (`vn::format(u8"{}", x)`, the same text `CommandValue::toString()` produces for a double), so help, the usage default and the canonical record agree to the character. The default in a usage line is spelled as the TOKEN it is (`detail::quotedToken`), the same function the canonical record uses, so `--label <text>?="a box"` is a line `tokenizeCommandLine()` reads back (`§6.10`).

2.8 **Text length counts grapheme clusters and a pattern matches the WHOLE value, in one implementation**: the rule lives beside the one that already exists for configuration.
Why: `G1` and `G6` — `ConfigItem` already declares "user-perceived characters" and a whole-string Qt regular expression (`appfw-config.md` F7), so a second copy would be a second dialect and a second length rule inside one library. Moving the measurement and the anchored compile into a private helper and pointing `ConfigItem.cpp` at it removes a duplication that exists today, rather than adding one (`G5`).
Paying: `G8` — one private header and its unit, plus a `ConfigItem.cpp` edit with no behaviour change.
Boundary: bytes and UTF-16 units are both wrong here (a combining sequence is one character; an emoji is one character); a widget that counts UTF-16 units must not enforce this bound (§6.5).

2.9 **The form reads the constraint's structure; it states no rule**: the integer row takes its spin range from the interval, the double row its validator range, the text row its pattern validator.
Why: `G1` and `C16` — a form that composed its own sentence or ran its own check would be a second refusal path with its own wording, and the declaration already states the rule (`D19` of the arguments page rejected a validating form). Reading the structure keeps the one rule and lets the widget prevent the mistake before dispatch refuses it.
Paying: `G7` — the dialog gains a `std::visit` over two arms; the product-facing `CommandInputForm` interface does not change.
Boundary: what a widget cannot express exactly stays dispatch's — an open bound (`x > 0`) is a closed spin range with dispatch refusing the endpoint, and a grapheme length has no widget limit at all. The form's only own refusal remains "a required field is blank" (`C16`).

2.10 **A rule that needs the document, a sibling parameter or the algorithm is not a constraint**: it stays in the command body, or in the product's kit when both front ends must agree, and comes back as `InvalidArguments` from the body.
Why: `G1` and `G5` — the declaration is process-lifetime data (2.9 of the arguments page) and cannot see a document; the boundary is the one `appfw-command-arguments.md` 2.15 already draws for the form and 2.10 for "the command is an entry, not the home of the business". `ratio ∈ (0, 1]` belongs to `kit::simplify`'s options, not to a double.
Paying: `G6` — a value rule can therefore be refused two ways, before and after the instance; the pre-flight half is the declaration's, the authoritative half is the kit's. When both state the same interval, the constant has one definition and two readers, and a test pins them together (`meshstudio`'s `ratio`: the kit's `kMinimumTriangleRatio` / `kMaximumTriangleRatio`, mirrored by both declarations, pinned by `test_gui` `MeshStudioTest.TheRatioDeclarationStatesTheKitsDomain`).
Boundary: a document-dependent *bound* may one day narrow a form's widget through a host hook beside `objectNames()` (`appfw-command-arguments.md` 2.23), but the rule stays the command's; there is no consumer for that hook today.

2.11 **What a constraint never touches**: the canonical record, replay, completion, availability, the instance entry, declared outputs.
Why: `G6` and `G8` — each of those already has an owner and a rule, and a constraint that reached into one of them would be a second answer. A value that fits serializes exactly as its kind's spelling, so `toString()` re-types the same call (`R2`); completion suggests `Choice` spellings and nothing else; availability is a query about the target, not about a value (`appfw-command-arguments.md` 2.20); the instance entry carries no arguments at all (2.7 there); an output has no caller to refuse it (2.13 there).
Paying: nothing — this point removes capability rather than adding it, and each removal is a rejected option in §7.
Boundary: the constraint does not appear in a `CommandRequirements`, a `CommandFlags`, or a `CommandAvailabilityReason`.

2.12 **The names say which question they answer, and no existing word is reused**: `CommandParameterConstraint` (a closed `CommandTextConstraint` / `CommandNumberInterval`, with `CommandNumberBound` as the interval's end) on the declaration, `constraintProblem` and `parameterExpectation` in the mechanism.
Why: `G4`, `G6` and `G12` — `Problem` is the repo's word for "what is wrong, in one sentence; empty when valid" (`declarationProblem`, `CheckedArguments::problem`), so the new checker joins that vocabulary instead of introducing a third shape. The declaration types carry the `Command` family word for the reason `CommandParameterKind` does: they are read under the `vn::appfw::` qualifier beside `ProgressHost` and `Document`, and a bare `NumberInterval` there reads as a framework-wide numeric concept that it is not — `CloseAnswer` and `CreationResult` stay bare because their names already say which act they answer.
Paying: `G8` — two new mechanism names and four declaration types; the four are header-only aggregates reached through one field, so this naming costs no ABI change of its own.
Boundary: a name that answers "may this run" is never spelled with `constraint`, and a name that answers "does this value fit" is never spelled with `available`. The mechanism names stay unqualified because `detail::` already states their home — `detail::constraintProblem` reads beside the existing `detail::declarationProblem`.

2.13 **Placement follows the declaration's own boundary: the SDK states what an author writes, the mechanism states what the framework does with it**: the four types enter `CommandDeclaration.hpp`; `constraintProblem` and `parameterExpectation` live in `CommandGrammar.hpp`; no `CommandManager` query is added.
Why: `appfw-command-arguments.md` 2.19 states the rule and the reason — a name enters the SDK because a consumer outside appfw needs it, and the five operations on a declaration already live in the private header. A form may not call the checker (`C16`), help reaches the phrase through the usage it already prints, and `commandUsage()` already answers "what may I type", so a `commandConstraint()` query would be the same question at a second address (`G2`, `G8`).
Paying: `G8` — the checker and the renderer are exported symbols in the private header only, as their five siblings are.
Boundary: if a product form ever needs the phrase itself (a custom row that is not a declaration row), that need is stated as a consumer and the name moves; it does not move "because a form might want it".

2.14 **Every existing declaration fact keeps its home — the fit audit**: the constraint adds one axis and moves nothing.

| Existing fact | What this design does to it | Verdict |
| --- | --- | --- |
| `CommandParameterKind` | unchanged; stays the parser and the prompt selector | kind = syntax, constraint = domain; no overlap |
| `required` | unchanged; still "the call must supply it" | a different subject from "the value may be empty" (`min_length = 1` is the second fact) |
| `default_value` | unchanged type; registration also checks it against the constraint | the default stays a value, the bound stays grammar (§2.7) |
| `choices` | unchanged; `Choice` keeps its closed set | folding it into the variant would rewrite conversion and prompting for no behaviour change (`D10`) |
| `extensions`, `require_existing`, `names_object` | unchanged; still picker facts the framework never checks (2.14, 2.23) | a constraint is what the framework DOES refuse; the two must not be mixed |
| `description`, `label` | unchanged; the numbers leave the description | one fact, one home: the constraint says the numbers, the description says the intent |
| `declarationProblem` | gains the declaration-side rules | same gate, same sentence shape (`C11`) |
| `checkArguments`, `assembleCall` | signature unchanged; the check joins the funnel | no new entry, no new carrier (2.4 of the arguments page) |
| `commandUsageText`, `parameterTypeLabel` | render the phrase instead of the bare type | one renderer, one grammar (§2.5) |
| `CommandParameterDialog` | reads the structure for widget limits | `C16` unchanged: it still enforces nothing of its own |
| `ConfigItem` | shares the grapheme and pattern mechanics | the change removes a duplicate rather than adding one (§2.8) |
| `CommandRequirements`, `CommandAvailability` | untouched | availability is not a value rule (2.20) |
| `CommandOutput` | untouched | a produced value is the command's own (2.13) |

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | The declared constraint | `CommandParameter::constraint` carries a closed `CommandTextConstraint` / `CommandNumberInterval`; the declaration stays the one grammar | landed |
| F2 | Admission at dispatch | one check in `detail::assembleCall`, declaration order, before defaults; every carrier reaches it | landed |
| F3 | Registration-refused declarations | arm/kind, bound order, equal-and-excluded, length order, uncompilable pattern, out-of-range default | landed |
| F4 | The expectation phrase | `parameterExpectation` renders usage, help, listing, CLI report and every refusal sentence | landed |
| F5 | Form limits | the generated dialog narrows spin and validator ranges from the constraint | landed |
| F6 | Shared text mechanics | grapheme count and whole-string pattern compile move to one private helper; `ConfigItem` reads it | landed |
| F7 | The kind's own invariant on every entry | typed values refuse a non-finite `Double` / `Point3d` coordinate; both converters refuse a blank `File` / `Directory` and a `Source` text that does not parse | landed |
| F8 | The non-empty name rule | the product commands that hand-write "must not be empty" declare `min_length = 1` instead | landed |

### 3.1.1 F1 The Declared Constraint

- **Behaviour**: a declaration states `std::optional<CommandParameterConstraint>`; `CommandTextConstraint` carries `min_length` / `max_length` as grapheme counts and a `pattern`; `CommandNumberInterval` carries an optional `CommandNumberBound` on each side, a bound being a `double` and an `excluded` flag. A parameter that states none is exactly what it is today.
- **Constraints** (C1, C2, C4, C5, C6): a constraint describes converted values only; it is immutable declaration data; only the arm its kind allows is legal; text lengths count grapheme clusters and a pattern matches the whole value.
- **Requirements** (R5): an undeclared constraint costs nothing — the value parses, converts and records as before.
- **Acceptance** (T1, T2, T11): see §8.
- **Caveats** (N1, N5): one constraint per parameter; an empty arms admits everything and is not the same as "no constraint".

### 3.1.2 F2 Admission at Dispatch

- **Behaviour**: `detail::assembleCall` walks the declaration in order; for every parameter the call supplies, `detail::constraintProblem` answers either an empty string or the sentence naming the parameter and the expectation. The first offender refuses the call; defaults are filled afterwards, the missing report last.
- **Constraints** (C3, C8, C10, C11): the check cannot read the document, a sibling or the command; it runs before the missing report; a refusal is `InvalidArguments` with the generated usage; the instance entry is untouched.
- **Requirements** (R1, R6): text tokens, typed values, a child call and document creation all reach it with the same sentence; the canonical record is unchanged.
- **Acceptance** (T3, T4, T5, T6): see §8.
- **Caveats** (N3, N4, N6): the refusal order is the declaration's, the check is after conversion and before the record.

### 3.1.3 F3 Registration-Refused Declarations

- **Behaviour**: `declarationProblem` refuses a constraint whose arm does not fit the parameter's kind, a bound that is not finite, an `Integer` bound that is not integral, `lower > upper`, equal bounds both excluded, `min_length < 0`, `min_length > max_length`, a pattern that does not compile, and a default value outside the constraint. The refusal names the set, the parameter and the fact.
- **Constraints** (C7, C9): the dialect is the one the shared helper declares; every one of these is decided without a call.
- **Requirements** (R2, R4): a default is checked once, here.
- **Acceptance** (T7, T8): see §8.
- **Caveats** (N2, N7): every registered declaration satisfies the fit; an unregistered instance carries no arguments and never parses.

### 3.1.4 F4 The Expectation Phrase

- **Behaviour**: `detail::parameterExpectation` answers the admitted set as a noun phrase — a choice's declared spellings (`one of mm, cm`, `the value mm`), or the kind plus the direction of a path (`output file`) and the declared constraint. `parameterUsage` uses it inside `<...>`, the console prompt puts it beside the description when the kind is not the whole rule, both refusal sentences and the typed entry's kind refusal say `expects <phrase>`, and the listing and `list-commands` print the usage they already print.
- **Constraints** (C7): the phrase is generated from the declaration and never hand-written.
- **Requirements** (R3): one phrase, every surface.
- **Acceptance** (T9): see §8.
- **Caveats** (N8, §6.2): a description states intent and never the numbers; a choice's set lives in `choices` and reaches the user only through this phrase.

### 3.1.5 F5 Form Limits

- **Behaviour**: the generated dialog sets `QSpinBox::setRange` from a closed integral interval, `QDoubleValidator::setRange` from a closed interval, and a `QRegularExpressionValidator` when a pattern is declared; otherwise the row is what it is today.
- **Constraints** (C12): the form states no rule; it renders one.
- **Requirements** (R7): a widget is narrowed only where it can express the constraint exactly.
- **Acceptance** (T10, T12): see §8.
- **Caveats** (§6.4, §6.5): no `QLineEdit::maxLength`, no second sentence.

### 3.1.6 F6 Shared Text Mechanics

- **Behaviour**: one private header and unit (`src/TextConstraint.hpp`) hold `graphemeClusterCount(const String&)` and the anchored whole-text compile/match; `ConfigItem.cpp` and the command checker both call them.
- **Constraints** (C6, C7): one measurement, one dialect.
- **Requirements** (R7): `ConfigItem`'s behaviour is unchanged.
- **Acceptance** (T2, T11): see §8.
- **Caveats** (§6.5, §6.6): the axes are different (commands are rejected, config is refused an edit) but the *answer* is shared.

### 3.1.7 F7 The Kind's Own Invariant on Every Entry

- **Behaviour**: `detail::convertTypedValue` refuses a non-finite `Double` and a non-finite `Point3d` coordinate, as `parseDoubleToken` already does for a typed token; both converters (`convertToken` and `convertTypedValue`) refuse a blank `File` / `Directory` and a `Source` text that `sourceFromText()` does not accept (`appfw-document-model.md` 2.9-2.10). The declarations' own kind comments ("a finite number", "a path names something") then hold on every entry.
- **Constraints** (C1): a kind's own invariant is enforced by the kind's converter, not by a constraint. A `String`'s empty text is a VALUE, so a text that must not be empty states `min_length = 1` (F8); a path's empty text is not a path at all, which is why the converter refuses it and no command body asks.
- **Requirements** (R6): the canonical record of a finite value or a named path is unchanged.
- **Acceptance** (T13): see §8.
- **Caveats** (§6.9): a `CommandNumberInterval` is not the place for finiteness — a value with no declared interval must still be finite.

### 3.1.8 F8 The Non-empty Name Rule

- **Behaviour**: the product commands that refuse an empty name declare `min_length = 1` and delete the hand-written check; the refusal sentence becomes the generated one.
- **Constraints** (C8): the refusal happens in the funnel, so it creates no instance, history entry or event.
- **Requirements** (R1): the console, the CLI, the form and a child call all refuse identically.
- **Acceptance** (T4, T14): see §8.
- **Caveats** (§6.3): `required` is not "non-empty"; only this rule is.

## 4. Public Interface

### 4.1 The Declaration (`CommandDeclaration.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `CommandNumberBound` | One end of an interval: `double value`, `bool excluded` | the spelling is the value spelling (§2.7) |
| `CommandNumberInterval` | An optional `lower` and `upper` bound; an absent end is unbounded | an empty interval is refused at registration |
| `CommandTextConstraint` | `min_length` / `max_length` as grapheme counts, `pattern` as a whole-string dialect | empty fields constrain nothing |
| `CommandParameterConstraint` | `std::variant<CommandTextConstraint, CommandNumberInterval>`; the arm must fit the parameter's kind | `std::optional` on the parameter states "no constraint" |
| `CommandParameter::constraint` | What a value must satisfy beyond its kind; `nullopt` = the kind is the whole rule | display fields keep their own contract |

### 4.2 The Mechanism (`src/CommandGrammar.hpp`, private)

| Interface | Contract | Notes |
| --- | --- | --- |
| `constraintProblem` | Why a converted value is refused, or empty when it fits | the check F2 calls; exported for the module's tests |
| `parameterExpectation` | The admitted values as a noun phrase | `parameterUsage` and both refusal sentences read it |
| `parameterTypeLabel` | The kind's label, kept as the phrase's private half | existing symbol; loses its direct call sites |
| `assembleCall` | Fills defaults and builds the record; now also refuses the first offending value | existing symbol; no signature change |
| `declarationProblem` | States every self-contradiction, including the constraint's | existing symbol; more sentences |

### 4.3 The Shared Text Mechanics (`src/TextConstraint.hpp`, `src/CommandLineToken.hpp`, private)

| Interface | Contract | Notes |
| --- | --- | --- |
| `graphemeClusterCount` | User-perceived character count of a text | moved out of `ConfigItem.cpp`'s anonymous namespace |
| `compileWholeTextPattern` | Compiles the declared dialect anchored to the whole value; empty = matches every text | `ConfigItem.cpp` and the command checker both call it |
| `matchesTextPattern` | Applies a compiled pattern; whole-value matching comes from `compileWholeTextPattern` | the one match both readers use |
| `isTokenSeparator` / `quotedToken` | What splits a line, and the token's spelling inside it (quoted and escaped only when it has to be) | moved out of `CommandArguments.cpp`; the canonical record and a usage line's default both read it, and the needs-quoting predicate stays file-local |

`TextConstraint.hpp` is named after the concept it implements - the text constraint `CommandTextConstraint` and `ConfigItem`'s text description both declare - not after a metaphor: `Shape` already means a declared output's structure in this module (`CommandShape`, `commandShapeKindName`, `shapeDeclarationJson`), so the former name `TextShape` read as a second meaning of the word. `CommandLineToken.hpp` is named after its domain and its unit: a token of a command LINE.

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

| # | Constraint |
| --- | --- |
| C1 | A constraint judges a CONVERTED value: it never parses text, never sees a token and never rewrites or normalizes the value. A kind's own invariant (a finite `Double`, a finite `Point3d`, a `File`/`Directory` that names something) is the converter's, not a constraint's. |
| C2 | A constraint is immutable declaration data cached at registration; dispatch, usage and the form read it. It is not re-consulted per keystroke by the framework, and no consumer mutates it. |
| C3 | A constraint cannot read the open document, another parameter, the command instance or the availability context. If the rule needs one of those it is not a constraint (§2.10). |
| C4 | Only the arm its kind allows is legal: `String` takes `CommandTextConstraint`; `Integer` and `Double` take `CommandNumberInterval`; `Point3d`, `File`, `Directory`, `Source` and `Choice` take neither, because a path's shape is `extensions` (picker policy, 2.14 there), a source's grammar is its converter's (`appfw-document-model.md` 2.9), and a `Choice`'s set is `choices`. A path's *emptiness* is not an arm either: the empty text is not a path, so the converter refuses it (F7). |
| C5 | Every `CommandNumberInterval` bound is finite; an `Integer` parameter's bounds are integral and within `int`; `lower <= upper`, and an equal pair is excluded on at most one side. |
| C6 | A text length counts grapheme clusters; a pattern matches the WHOLE value; `min_length <= max_length` and neither is negative. |
| C7 | The pattern dialect is the one configuration already declares (`ConfigItem::regularExpression()`, `appfw-config.md` F7) and is compiled by the same helper; an empty pattern is unconstrained. |
| C8 | `detail::assembleCall` checks the supplied values in declaration order, after conversion and before defaults and the missing report; the first offender refuses the call. |
| C9 | `declarationProblem` refuses a constraint that breaks C4, C5, C6 or C7, and a default value outside its parameter's constraint. |
| C10 | A refusal is `CommandStatus::InvalidArguments`, with one sentence followed by the generated usage; no instance is built, nothing enters history and no `executing` / `executed` event fires. |
| C11 | The instance entry is unchanged: it carries no arguments and checks none (`appfw-command-arguments.md` 2.7). |
| C12 | A form renders the constraint's STRUCTURE; it composes no sentence and performs no check of its own beyond a blank required field (`C16` there). |

### 5.2 Requirements

| # | Requirement |
| --- | --- |
| R1 | Every entry that converts values — text tokens, typed values, a child command, a document type's creation values — reaches the same check and the same sentence. |
| R2 | The canonical record is unchanged: a constrained value serializes as its kind's spelling, so a replay re-types the same call. |
| R3 | Usage, `--help`, the listing, the CLI report, the console prompt and the refusal sentences state the same expectation phrase. |
| R4 | A default value is checked exactly once, at registration. |
| R5 | A parameter with no constraint behaves exactly as before: same conversion, same record, same sentences. |
| R6 | A form narrows a widget only where the widget expresses the constraint exactly; everything else is dispatch's to refuse. |
| R7 | The declaration's other facts (`kind`, `required`, `default_value`, `choices`, `extensions`, `require_existing`, `names_object`, `label`, `description`) keep their existing meaning and their existing owner. |

### 5.3 Invariants

| # | Invariant |
| --- | --- |
| N1 | One constraint per parameter; one admission rule per value; one funnel that applies it. |
| N2 | Every declaration that reached the registry has a constraint whose arm fits its kind — the illegal pair exists only between an author's edit and the registration that refuses it. |
| N3 | A refusal never depends on the order a caller supplied its values. |
| N4 | The check runs after conversion and before the canonical record, so the record never contains a value the constraint refuses. |
| N5 | "No constraint" (the optional is empty) and "a constraint that admits everything" (an empty `CommandTextConstraint`) are different declarations with the same effect; only the first says nothing. |
| N6 | The first refused parameter can be located from the sentence alone: it names the parameter and the admitted set - a choice's spellings included. |
| N7 | A form refuses nothing dispatch would accept, and dispatch refuses nothing a form showed as legal without saying why. |
| N8 | A description states intent; the numbers live in the constraint and reach the user only through the expectation phrase. |

## 6. Caveats and Traps

### 6.1 A constraint that asks the document

- How it fails: the author needs "the parent must exist in this definition" and reaches for a callback or a dynamic arm; the declaration is cached for the process lifetime (2.9 there) and is read by a listing with no document open, so the answer is either stale or unavailable, and the CLI cannot print it.
- How to detect it: the value cannot be decided at registration — the check would need a target; or the declared type has a member a document would fill.
- How to prevent it: §2.10 — the rule stays in the command (or in the kit both front ends link) and comes back as `InvalidArguments`; when a pre-flight copy matters, the declaration states the *same constant* the kit owns and a test pins the two together (`meshstudio`'s `ratio` is the worked case).

### 6.2 Two renderings of one number

- How it fails: `description` says "(0-1)" while the declaration says `(0, 1]`; the help prints one and the refusal prints the other, and one of them is wrong the day the interval changes.
- How to detect it: a usage test that compares the rendered line against the declared interval, plus a review of every new constraint that arrived with numbers in its description.
- How to prevent it: N8 — the numbers are written once, in the constraint; the description keeps the noun phrase for the user ("Fraction of triangles to keep").

### 6.3 Reading `required` as "non-empty"

- How it fails: `required` means the CALL supplies the parameter; `--name ""` supplies an empty text, converts as a `String` and reaches the body, which refuses it with a sentence of its own.
- How to detect it: `!value.has_value() || value->empty()` in a body for a `String` parameter — after F8 the robotstudio commands that name a link, a material, an object or a coordinate declare `min_length = 1` instead (`test_gui` `RobotStudioTest.AnEmptyLinkNameIsRefusedByTheDeclaration`). For a `File`/`Directory` the same shape is dead code, not a rule: the converter already refused the blank (F7).
- How to prevent it: `min_length = 1` (F8). The two facts stay separate: presence is the declaration's `required`, content is the constraint.
- What no longer is: an empty PATH. The empty text is not a path, so both converters refuse it (F7) and `add_device`, `add_rigid_object` and the geometry reader read the value the declaration guaranteed instead of asking. Only the geometry reader keeps a check, and it is the *other* fact - `input` is optional there because `shape` decides which argument applies (C3).

### 6.4 A form that renders its own sentence or runs its own check

- How it fails: two wordings for one refusal, and a form whose "valid" answer dispatch then refuses — or worse, a form that accepts what the command cannot do. `D19` of the arguments page rejected the validating form; `C16` keeps it a reader of the declaration.
- How to detect it: `constraintProblem` called from `src/gui/`, or a product form composing a sentence with a range in it.
- How to prevent it: §2.9 — structure in, no text out; the phrase is the usage's and the refusal's.

### 6.5 A widget that counts a different unit

- How it fails: `QLineEdit::maxLength` counts UTF-16 code units, so a name of three graphemes (a combining sequence, an emoji with a modifier) is refused by the form and accepted by dispatch — or the reverse, depending on which side is trusted.
- How to detect it: the grapheme test (T2) plus a form test with a multi-code-unit name.
- How to prevent it: no widget limit for a declared length; the pattern validator is the only text widget rule, and it answers the same question dispatch asks.

### 6.6 A second pattern dialect

- How it fails: `std::regex` in the checker and Qt's engine in the form, or an unanchored match in one and an anchored one in the other; a form accepts a value the CLI refuses, and the user cannot tell which is right.
- How to detect it: a pattern whose meaning differs between the engines (a trailing `$`, a lazy quantifier) in a shared test, and any second `#include <regex>` under `src/`.
- How to prevent it: C7 — one helper compiles one dialect, anchored, and both readers call it.

### 6.7 A default outside the constraint

- How it fails: the declaration's default is what a call without that parameter receives, so an out-of-range default makes an optional parameter unusable while the declaration reads as valid.
- How to detect it: registration (C9); a dispatch-time check would never see it, because the default does not come from the caller.
- How to prevent it: F3 — the default is verified where the declaration enters the process.

### 6.8 A constraint used as availability

- How it fails: "the ratio does not apply to this format" is written as an interval, so the command is offered, the form shows a field, and the refusal names a value the user never typed.
- How to detect it: a constraint whose bound would change with the selected parameter set or the target.
- How to prevent it: C3 and §2.11 — that fact is a `CommandRequirements` or the command's `availability()`, and a parameter set that does not apply is already expressed by *not declaring* the parameter in that set (`appfw-command-arguments.md` 2.6).

### 6.9 A finite number is not a range

- How it fails: no interval is declared, so the interval check runs nothing; if the kind's converter did not own finiteness, a NaN would reach the body. It does (F7), and `NaN` compares false against every bound, so an interval would even refuse it by accident and hide where the rule belongs.
- How to detect it: a declared interval whose real requirement is "a number at all"; a `Point3d` box used to reject a non-finite coordinate.
- How to prevent it: C1 — the kind's converter owns finiteness (`convertTypedValue` for a typed value, `parseDoubleToken` for a token); the constraint owns only the declared interval, and an undeclared interval still admits only finite numbers.

### 6.10 A usage line that is not a command line

- How it fails: the usage prints a parameter's default with `CommandValue::toString()`, so a text default holding a space reads `--label <text>=a box` - a line a user copies back and the tokenizer splits into two tokens, or a refusal for a value the help itself showed.
- How to detect it: a default whose text has whitespace, a quote or a backslash; a copy of the usage line that does not replay.
- How to prevent it: §2.7's boundary - a token is spelled by `detail::quotedToken`, the same function the canonical record uses, so one fact has one address. The check is `CommandGrammarTest.AUsageDefaultIsSpelledAsTheTokenItIs`.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | A predicate (`std::function`) on the declaration | A closure cached for the process lifetime points into the declaring plugin's code and nothing revokes it (6.12 there); help, the form and the listing cannot read it; and it would be a second validator beside dispatch (`G1`, `G4`, `G10`). | none |
| D2 | Flat optional fields on `CommandParameter` (`min_length`, `max_length`, `pattern`, `minimum`, `maximum`) | A sentinel for "unset" (and `0` is a legal minimum length), illegal combinations that must be refused at registration, and an ABI change per future constraint; `ConfigItem`'s `hasRange()` + `bad_any_cast` accessors are the shape this list would recreate (`G4`, `G1`, `G10`). | none |
| D3 | `validate(...)` / `isValidValue(...)` as the checker's name | Hides the return shape, imports `QValidator`'s three-state, mutating behaviour, and adds a third word where the repo already has `isValid*` (bool) and `*Problem` (sentence) (`G4`, `G6`). | none |
| D4 | `constraintViolation(...)` as the checker's name | JSR 380's word; this repository says "problem" in `declarationProblem`, `CheckedArguments::problem` and every refusal sentence, and one question gets one word (`G6`). | none |
| D5 | `CommandParameter` as a kind-discriminated variant | Buys compile-time prohibition of the arm/kind pair, but rewrites every reader (prompt, dialog, completer, usage, conversion) while `CommandOutput` still needs the enum, so one kind would have two spellings (`G1`, `G10`). | none |
| D6 | A `CommandValue` as a numeric bound's type | It is the vocabulary of a value a CALL carries; a bound is grammar. It admits `String` and `Point3d` in a "number bound" and carries a heap arm into every cached table (`G1`, `G14`, `G10`). | none |
| D7 | `ValueDomain` / `ValueShape` as the type's name | Both are false friends in this repository: a curve's parameter domain and a product's geometry shape. `Constraint` is already this rule's word in prose (`G4`, `G1`). | none |
| D8 | A textual rule grammar (a JSON-schema-like string) | The declaration is C++, not a wire format; a grammar would need its own parser, validator and error messages (`G8`, `G7`). | none |
| D9 | A constraint on `CommandOutput` | A produced value is the command's own and is checked against its kind exactly (2.13 there); there is no caller to refuse. | none |
| D10 | Folding `choices` into the constraint variant | `Choice` canonicalizes the spelling and selects a drop-down; moving the set would rewrite conversion, prompting and completion for no behaviour change (`G10`). | none |
| D11 | A `CommandTextConstraint` on `File` / `Directory` | A path's shape is `extensions`, which the framework deliberately never checks (2.14 there); a pattern would be a second answer to that question (`G1`). | none |
| D12 | A `Point3d` box now | No consumer; adding an arm later is one alternative, two `switch` cases and one registration rule, so nothing is lost by waiting (`G8`, `G9`). | none |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | A declared constraint reaches the command body as the same typed value; a value inside every open and closed end is admitted | `test_appfw` `CommandArgumentsTest.*` |
| T2 | Length counts graphemes: a combining sequence and a joined emoji count once; a multi-code-unit name inside the bound is admitted | `test_appfw` |
| T3 | A text-token call outside the interval is `InvalidArguments` with the expectation sentence and the usage; nothing is instantiated | `test_appfw` |
| T4 | The typed entry (`fromValues`) refuses the same values with the same sentence | `test_appfw` |
| T5 | A child command's constraint refuses the child and reaches the parent unchanged | `test_appfw` |
| T6 | A document type's `creation` set obeys the same constraint (`checkArguments` is shared) | `test_appfw` |
| T7 | Registration refuses: arm/kind mismatch, `lower > upper`, equal-and-excluded, `min_length > max_length`, uncompilable pattern, non-integral `Integer` bound, default outside the constraint | `test_appfw` |
| T8 | A `Choice`, a `Point3d`, a `File`, a `Directory` and a `Source` may declare no constraint; declaring one is refused | `test_appfw` |
| T9 | Usage, `--help`, `list-commands` and the CLI report print the same expectation phrase | `test_appfw` / `test_cli` |
| T10 | The generated form sets the spin and validator ranges and installs a pattern validator; a blank required field is still its only own refusal | `test_gui` `CommandParameterDialogTest.*` |
| T11 | An undeclared constraint changes nothing: the canonical record, its replay and every sentence are the ones of today | `test_appfw` |
| T12 | A present-but-wrong value never opens the form and never prompts on the console (C5) | `test_gui` / `test_appfw` |
| T13 | A non-finite `Double`, a `Point3d` with a non-finite coordinate and a blank `File` are refused by the typed entry (the blank path on the token entry too) | `test_appfw` `CommandArgumentsManagerTest.ANonFiniteNumberIsRefusedByTheTypedEntry`, `.AnEmptyPathIsNotAValue` |
| T14 | A product command that declares `min_length = 1` refuses an empty name with the generated sentence and no hand-written check remains | `test_gui` `RobotStudioTest.AnEmptyLinkNameIsRefusedByTheDeclaration` |

## 9. Status and Evolution

### 9.1 Current Status

F1–F8 are in the tree. Batch A: the four declaration types, `constraintProblem` with its check in `assembleCall`, the registration rules, `parameterExpectation` rendering the usage and the refusals, the form's widget limits, and the shared text mechanics that `ConfigItem` now reads. Batch B (F7): `convertTypedValue` refuses a non-finite `Double` and a non-finite `Point3d` coordinate, so the kind's "a finite number" holds on the token entry and the typed entry alike. Batch C (F8): the nine robotstudio commands whose name, material, parent or coordinate content is refused when empty declare `min_length = 1` and read the value the funnel guaranteed instead of re-asking. Batch D: `meshstudio`'s ratio domain is the kit's `kMinimumTriangleRatio` / `kMaximumTriangleRatio`, `simplify()` refuses against those constants, and `simplify`'s `ratio` declaration states the same interval instead of a second hand-written check. (The standalone `simplify` CLI action declares `--ratio` against the same kit constants; the session `simplify` command declares the same interval.)

What stays a body rule is stated where it lives: a rule that reads the document, a sibling parameter or the algorithm stays in the command or the kit (§2.10) - the geometry reader's `input` is optional because `shape` decides, so its presence check is that rule, not a copy of "a path names something" (F7).

Batch E (the phrase is the whole answer): `parameterExpectation` states a choice's declared spellings (`one of mm, cm` / `the value mm`), so the usage line, the console prompt and the typed entry's kind refusal stop composing their own sets or saying `expects choice`; `parameterUsage`'s default is spelled by `detail::quotedToken`, the function the canonical record uses.

Batch F (the interval reaches the product): every index in the `robotstudio` commands (`set_visual` / `set_collision`'s shared factory, `remove_visual`, `remove_collision`, `assign_visual_material`) declares `lower = 0` and drops its `*x < 0` check; every RGBA channel (`add_material`, `set_material_color`) declares `channelInterval()` (`[0, uint8_t::max()]`) from `MaterialEditSupport`, loses `, 0..255` from its description, and `colorFromArguments` converts instead of re-checking.

`test_appfw` (`CommandArgumentsTest`'s constrained probe, declaration variants, finiteness case, phrase and token-spelling cases; `DocumentTest`'s constrained creation set), `test_meshstudio`, `test_gui`, `test_cli` and both product plugins are green. `appfw-command-arguments.md` 2.24 points here, and it keeps owning the declaration and the funnel.

### 9.2 Known Gaps and Backlog

- A `Point3d` box, a path pattern and a `Choice` length are `D11` / `D12` / `D10`: no consumer, and each would be an arm plus one rule.
- A document-dependent bound has no host hook: the day a form must narrow a widget from the open document, that hook is designed beside `objectNames()` (`appfw-command-arguments.md` 2.23) and the command stays the authority (§2.10).
- A cross-parameter rule ("`lower < upper`") has no declaration home and is not planned; it stays in the body.
- The trigger that reopens the boundary itself: a second product wants a declaration-driven form **and** a rule the closed vocabulary cannot state. Until then a rule that does not fit is a body rule, not a new arm.
- The gated work lives in `../backlog/appfw-command-arguments.md`; this page adds no backlog row of its own.

### 9.3 Compatibility and Migration

`CommandParameter` gains one field and the three types it can hold, and every plugin returns its declared tables by value, so the plugin ABI moves to **32u** (the tree is at 31u, `Plugin.hpp`): every plugin is rebuilt before it loads. A command that declares no constraint is unaffected — its default-constructed optional is empty, and its tokens, its record, its statuses and its sentences are the ones it had. The one spelling that moves without changing is a path's label: `output file` stops being added by `parameterTypeLabel` at a call site and becomes the phrase's own text, unchanged to the reader.

The batches, each committable on its own:

| Batch | Content | State |
| --- | --- | --- |
| A | the four declaration types, `constraintProblem`, `parameterExpectation`, the check in `assembleCall`, the registration rules, the form limits, the shared text helper, this page's status, the ADR | landed (`test_appfw` / `test_gui` green; no declared constraint means no behaviour change) |
| B | `convertTypedValue` refuses a non-finite `Double` / `Point3d` (F7) | landed (`test_appfw`); a typed call that carried `NaN` is now `InvalidArguments`, while a token call already was |
| C | the product commands declare `min_length = 1` and delete their hand-written emptiness checks (F8) | landed (`test_gui`); the nine String sites now refuse with the generated sentence, and the empty-PATH sites stay body rules (C4) |
| D | `meshstudio`'s `ratio` interval moves into the kit's constant, the two declarations mirror it, a test pins them | landed (`test_meshstudio`, `test_gui`); the rule keeps one definition and gains a pre-flight half |
| E | `parameterExpectation` states a choice's spellings; the usage and the console prompt stop composing them; the usage default is spelled as a token | landed (`test_appfw`, `test_cli`); the same call now reads `one of mm, cm` in help and in a refusal |
| F | the product's indices and RGBA channels declare their interval and drop the hand-written checks | landed (`test_gui`, `test_appfw`); the form narrows a channel to a byte and an index to `>= 0` for free |
| G | the path kinds refuse a blank value in both converters (F7); `add_device`, `add_rigid_object` and the geometry reader lose their own emptiness checks | landed (`test_appfw`, `test_cli`); the last hand-written "must not be empty" checks are gone |

An ADR lands with batch A if the decision is re-litigated — the argument for "data, not a callback" is §2.1 and §7 here, and the naming record is §2.12.

## 10. References

### 10.1 Code

- `CommandDeclaration.hpp` — the vocabulary an author declares.
- `CommandGrammar.hpp` / `CommandGrammar.cpp` — the operations on a declaration: `declarationProblem`, `checkArguments`, `assembleCall`, the kind and type labels, the expectation phrase, and the usage generator.
- `CommandLineToken.hpp` / `CommandLineToken.cpp` — what splits a command line and how a token is spelled; the canonical record and the usage default both read it.
- `CommandManager.cpp` — the token entry and its conversion, the only other caller of `assembleCall`.
- `CommandParameterDialog.cpp` — the generated form and the widget it builds per kind.
- `ConfigItem.hpp` / `ConfigItem.cpp` — the existing declaration with `lengthRange()`, `regularExpression()` and `range()`, and the grapheme/pattern mechanics this design shares.
- `Operations.hpp` / `Simplify.cpp` / `SimplifyCommand.cpp` — `meshstudio`'s worked case: the kit's `kMinimumTriangleRatio` / `kMaximumTriangleRatio`, the algorithm's refusal, and the `simplify` declaration that mirrors the interval; the standalone MeshStudio `simplify` action uses the same kit constants in `src/apps/meshstudio/cli/CliActions.cpp`.
- The empty-name migration: `grep -rn 'needs a .*name' src/apps/robotstudio/plugins/robotstudio/src/commands/` returns only the facts that are not a name's content (an index, a path).
- The interval's product consumers: `GeometrySupport.cpp` (the geometry edit factory), `RemoveVisualCommand.cpp`, `RemoveCollisionCommand.cpp`, `AssignVisualMaterialCommand.cpp`, `AddMaterialCommand.cpp`, `SetMaterialColorCommand.cpp`, and `MaterialEditSupport.{hpp,cpp}` for `channelInterval()` and the colour read.

### 10.2 Documents and ADRs

- `appfw-command-arguments.md` — the declaration, the one validator, the funnel (2.4), registration data (2.9), the picker facts (2.14, 2.23), the mechanism/SDK split (2.19), availability (2.20).
- `appfw-config.md` — the configuration declaration whose String constraints this page follows (F7).
- `appfw-command-manager.md` — 2.10: a command is an entry, not the home of the business rule.

### 10.3 External Sources

- Qt: `QValidator` (`validate` mutates and answers `Intermediate`) — the shape this design rejects for a complete answer; `QRegularExpression::anchoredPattern` — the whole-string compile.
- .NET `System.ComponentModel.DataAnnotations`: `[Range]`, `[StringLength]`, `[RegularExpression]` are declared data read by a validator — the closest analogue of this design; `IValidatableObject.Validate` is the walker over them.
- Jakarta Bean Validation (JSR 380): `@Min` / `@Max` / `@Size` / `@Pattern` plus `Validator.validate` returning violations — constraints are data, the checker returns the reason.
- Blender operator properties: `FloatProperty(min=, max=)` drives both the UI and the check, while `poll()` answers enablement and `execute()` keeps the domain rule — the same three-way split as 2.20 there.
- click (`IntRange`, `FloatRange`, `Choice`), Rust `clap` (`value_parser`) — a parser library may refuse before running; `clap`'s parser is a callback, which `D1` rejects for a declaration cached across a plugin boundary.
