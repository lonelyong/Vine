# ADR-2026-12-09: A command parameter's value constraint is declared data

- Status: accepted
- Date: 2026-12-09
- Related: `../design/appfw-command-constraints.md`, `../design/appfw-command-arguments.md` §2.4 / §2.9 / §2.19, `../design/appfw-config.md` F7; tests `test_appfw` (`CommandArgumentsTest`, `DocumentTest`) and `test_gui` green with the first batch.

## Background

A declared command parameter answered two questions: what a token converts to (its kind, its choices) and what a host offers to pick (extensions, direction, candidate names). It did not answer "which converted values are acceptable", nor even "may this value be empty". Four consequences were visible: usage could name `<number>` but not the range; the generated form opened an integer row at the whole `int` range; product commands restated the same value rule (meshstudio's `ratio` in two commands, robotstudio's "must not be empty" in every create and rename command); and a programmatic call learned the rule only after dispatch had built the command.

The framework already owned this vocabulary for configuration: `ConfigItem` declares `lengthRange()`, `regularExpression()` and `range()`, states a grapheme length and a whole-string pattern, and validates each through a typed accessor (`.ai/design/appfw-config.md` F7). A command parameter could not, although both are declarations cached for the process lifetime and both are read by a generated editor.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. A closed `CommandParameterConstraint` variant (`CommandTextConstraint` / `CommandNumberInterval`) checked at the one funnel and rendered by one phrase | Help, the form and dispatch read one fact; a contradiction cannot be written; a new constraint kind is data (one arm, two switches) | `CommandParameter` widens, so the plugin ABI moves once; a bound is a plain `double`, so integrality is a registration rule |
| B. A `std::function` predicate on the declaration | Any rule expressible in C++ | The declaration is process-lifetime registration data, so the closure points into the declaring plugin with nothing to revoke it (the trap `.ai/design/appfw-command-arguments.md` 6.12 records); help and the listing cannot read it; and it would be a second validator beside dispatch |
| C. Flat optional fields (`min_length`, `max_length`, `pattern`, `minimum`, `maximum`) | No new type; nearest to `ConfigItem`'s shape | A sentinel convention for "unset" (`0` is a legal minimum length), illegal combinations that must be refused anyway, and an ABI change per future constraint; `hasRange()` + `bad_any_cast` is the accessor shape this recreates |
| D. A textual rule grammar (JSON-schema-like) | Rules could arrive from data | A grammar needs its own parser, validator and messages, and the declaration is C++ rather than a wire format |
| E. `CommandParameter` as a kind-discriminated variant | The arm/kind pair becomes unrepresentable at compile time | Every reader (prompt, dialog, completer, usage, conversion) is rewritten, while `CommandOutput` still needs `CommandParameterKind`, so one kind gets two spellings |
| F. A `CommandValue` as the bound's type | Symmetry with `default_value` | It is the vocabulary of a value a CALL carries, not of a grammar constant; it admits `String` and `Point3d` in a "number bound" and carries a heap arm into every cached table |

## Decision

Option A. `CommandParameter` gains `std::optional<CommandParameterConstraint>`, a closed variant of `CommandTextConstraint` (grapheme length and a whole-value pattern) and `CommandNumberInterval` (two optional `CommandNumberBound`s with an excluded flag). `detail::constraintProblem` refuses the first supplied value that does not fit, inside `detail::assembleCall` — after conversion, before defaults and the missing report, in declaration order — so the text entry, typed values, a child command and a document's creation values all meet one check with one sentence. `detail::parameterExpectation` renders the admitted values as one noun phrase that usage and every refusal sentence read. `declarationProblem` refuses a declaration that contradicts itself (an arm that does not fit the kind, inverted or equal-and-excluded bounds, a fractional `Integer` bound, an unordered length range, an uncompilable pattern) and a default outside its constraint. The generated form narrows a spin or validator range from the same fact and states no rule of its own. The grapheme count and the whole-string pattern compile move into one private helper that `ConfigItem` now shares. The four types carry the `Command` family word because they are read under the `vn::appfw::` qualifier and belong to one declaration, the same reason `CommandParameterKind` states its family.

The plugin ABI is **32u**: `CommandParameter` crosses the plugin boundary by value.

## Consequences

- Good: one fact answers three readers (`G1`, `G4`); the declaration cannot state a contradiction (`G4`, `G12`); a command body stops restating a value rule that belongs to its declaration; help and the CLI report the admitted set from the declaration; the grapheme and pattern rule has one implementation instead of `ConfigItem`'s private copy.
- Bad / cost: the ABI moves for every plugin; a regex is compiled once per declared call (measured "a click", not a per-frame path — no cache is added until one is measured to be needed); a rule that depends on the open document or a sibling parameter is still refused late by the command body, and the design deliberately leaves it there.
- Trigger (when to reopen): a second product wants a declaration-driven form **and** a rule the closed vocabulary cannot state (a `Point3d` box, a path pattern, a cross-parameter rule). Until then a rule that does not fit is a body rule, and a new arm is added as data — one alternative, two `switch` cases and one registration sentence.
