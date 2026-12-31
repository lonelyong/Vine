# appfw's command arguments

> **Status**: living (F1-F4 and F7-F18 are in the tree)
> **Last verified**: 2026-12-31
> **Scope**: tokenising one line of text; the declared parameter model (kinds, parameter sets); the three carriers (text tokens, typed values, an instance); dispatch validation, defaults and the prompting policy; the invocation entries and their prompt / error / exit behaviour; help, completion and the canonical record; declared outputs and the result-to-input boundary. Object parameters, record/list results, a text pipeline, units and dimensions are not covered.
> **Sources**: `Command.hpp`, `CommandDeclaration.hpp`, `CommandAvailability.hpp`, `CommandInputRequest.hpp`, `CommandGrammar.hpp`, `CommandArguments.hpp`, `CommandManager.hpp`, `CommandManager.cpp`, `CommandAvailability.cpp`, `CommandGrammar.cpp`, `UserIO.hpp`, `gui/CommandInputForm.hpp`, `gui/CommandInputFormRegistry.hpp`, `CliApplication.cpp`, `tests/test_appfw/CommandArgumentsTest.cpp`, `tests/test_cli/CliApplicationTest.cpp`, `tests/test_gui/test_gui.cpp`
> **Backlog**: `.ai/backlog/appfw-command-arguments.md`

## 1. Overview

### 1.1 Problem and background

The carrying mechanism came first: one line is tokenised once, the tokens travel with the execution frame, and `toString()` is a replayable record. Without a declaration, what a command *means* by its tokens is its own code: before this model landed, `test_createbox` parsed two spellings by hand, asked through `UserIO` for what was missing, wrote its own usage and decided how an error read. Three consequences followed.

- Every parameterised command copied the same parse / prompt / usage / error-text triple, and the copies drifted: only the quoting dialect was shared.
- No consumer could describe a command's parameters before it ran, so there was no generated help, no parameter completion and no parameter column in a listing.
- The declarations that already existed (`CommandRequirements`, `CommandFlags`) answered "may this run", not "is this call well formed"; the second question had no owner.

The invocation entries were uneven. The console text entry (`executeCommandLineAsync()`) tokenises; the programmatic name entry (and the CLI's former one-shot path, removed with `exec`) uses an already-built `CommandArguments`; a parent may hand an instance to `executeCommandAsync(Command*)` or `executeChild(unique_ptr<Command>)`. All of them shared the carrier but not a validator, and a malformed invocation reached the caller as `CommandStatus::Failed` - which the CLI mapped to exit 1, while the CLI's own grammar errors exit 2.

`CommandResult::data()` is a `std::any` and no command in the tree sets it. It names no contract, so it cannot serve as a channel between two commands: a parent could only guess at a child's payload with `any_cast`. F15 adds the declared half: a command names each value it may produce and the kind it holds, the body sets it by name, and the framework checks every produced value before the result leaves the manager.

### 1.2 Goals

- One declaration per command (kind, required, default, choices, position, short name, description, parameter set) that drives parsing, defaults, prompting, help, completion and the listing.
- One validator for every entry: text tokens, typed values and the name entry produce the same canonical arguments and the same refusal text.
- A closed typed value vocabulary (`CommandValue`) shared by parameters and declared outputs; `std::any` is not a command-to-command channel.
- A declared output contract: named, typed result values a parent reads by name, checked once where every run reports its result.
- Prompting only where it belongs: the text entry in an interactive host. Every programmatic entry refuses a missing required parameter with the usage text.
- A distinct `InvalidArguments` outcome, so the CLI keeps exit 2 for a malformed command line and exit 1 for a command that ran and failed.
- A canonical record (history and events) that replays to the same values, whichever entry produced it.

### 1.3 Non-goals

- Object parameters (a document, view or plugin named by a stable id and resolved at dispatch): backlog T4.
- A text pipeline (`a | b`): composition happens through child commands and their declared outputs (§2.10, F15); the pipeline itself is backlog T9.
- Units and dimensions, environment or configuration-file defaults.
- A generated parameter panel (Blender's redo panel): no consumer (G8). The GUI's PRE-RUN form is F16; a panel that edits the last run's parameters after the fact is still not designed.
- A serialized object payload flowing between commands: a declared value is a leaf, a record of named shapes or a list of one shape (`CommandShape`, F15) - a record or a list is a SHAPE the declaration carries, never a kind of its own (`D21`) - and no payload whose contents the framework cannot check is designed (`D14`, `D20`).

### 1.4 One-paragraph conclusion

**A command states its parameters once, as data cached at registration; every entry validates through one function into one canonical carrier that holds typed values; the text entry in an interactive host is the only one that asks for what is missing; a malformed invocation is `InvalidArguments`, never a failed command; a command names the values it produces, checked once where its result is reported; and a command that feeds another does so by running it as a child and reading its declared outputs, not by turning `data()` into arguments.**

## 2. Design Points

2.1 **Tokenising is lexical and framework-wide; interpreting tokens belongs to the declaration, or to the command when there is none**: quoting and escaping are global conventions and a copy per command forks the dialect; but "what `-l 10` means" is a grammar, and a grammar has an owner. A declared command's grammar is its declaration; an undeclared command keeps reading `tokens()` itself.
Why: G1 (one definition of the dialect) and G6 (one tokeniser, one dialect). Paying: G4 - `tokens()` must stay meaningful for undeclared commands, so the framework keeps two readings of one argument list; a declaration adds meaning, it never removes the old reading.
Boundary: the tokeniser interprets nothing, including `--`; the parser (dispatch) interprets the declaration's grammar.

2.2 **The carrier holds canonical tokens and typed values**: `CommandArguments` keeps the token view for undeclared commands and for replay, and gains a name-keyed value view built by the validator when the command declares parameters. It has value semantics, is immutable during the execution and is destroyed with the frame.
Why: G4 (one carrier, one lifetime) and G10 (nothing outlives its frame). Paying: G10 - the type grows by a map, so its layout is part of the plugin ABI.
Boundary: it carries no command name, no type information beyond `CommandValue`, and no reference into the declaration.

2.3 **Passing happens once, at dispatch**: all entries funnel into one dispatch that resolves the name, the declaration, the parameter set and the target; text tokens and typed values are validated by the same function; only that function fills defaults and produces the canonical form.
Why: G3 (one readable flow) and G1 (one validator). Paying: G7 - dispatch absorbs work the command used to do; the command body keeps the operation's own work - host orchestration and the call into the business layer - never argument parsing (`appfw-command-manager.md` 2.10).
Boundary: the instance entry takes an already-built command and does not parse (§2.7).

2.4 **A record is a replay**: `toString()` is the canonical form - the parameter-set discriminant first when it is not the default set, then `--name value` in declaration order, enum values in their declared spelling - and `tokenizeCommandLine(toString())` followed by parsing yields the same values. An undeclared command's canonical form stays its original tokens. One assembly step writes it: `detail::assembleCall(declaration, provided)` fills the defaults, names the missing parameters and builds the record, so the token entry and the typed entry cannot leave two different records behind. A test holds the stable facts of a refusal - the status, the generated `usage:` line and the bound it names - never a translated sentence, because the host's language is not part of the contract.
Why: G4 (a record means what it says). Paying: history text is longer than what the user typed, and the original wording is not kept anywhere.
Boundary: only declared, serialisable kinds appear in the canonical form (D8).

2.5 **The command line wins; only what is missing is asked for**: a token that is present but wrong is `InvalidArguments` plus the usage, never a second prompt; prompting fills only missing *required* parameters and happens only through the text entry. The interactive fallback moves from the command to the framework (F10).
Why: G4 (a typed value is an answer, not a hint) and G8 (the consumer exists: `test_createbox`). Paying: G6 - a declaring command no longer chooses its own prompt order; the declaration fixes it.
Boundary: a command with no declaration keeps asking through `UserIO` itself, exactly as today.

2.6 **A variant is an explicit discriminator, not a token count**: the declaration may hold several parameter sets, each with a discriminant token and at most one marked `is_default`; the default set's discriminant may be omitted, and naming it does not change the canonical record. Two discriminants, or a token that fits no set, are refused outright. A different result object or a different algorithm is still two commands (G1).
Why: G9 (a new spelling is data, not a branch in dispatch) and G6 (one mechanism for the console and for a macro). Paying: G8 - parameter sets exist because `test_createbox` needs two; a single-set command pays nothing.
Boundary: help and completion group by set; each set's parameters are validated independently.

2.7 **One declaration, three carriers, one validator**: the text entry carries tokens; `CommandArguments::fromValues` carries proposed typed values; the instance entry carries the command's own fields. The first two validate through one function against the declaration; the instance entry bypasses parsing, is documented as doing so, and reports a warning when the command declares parameters. `fromValues` has two C++ shapes - an initializer list and a run-time value list - because a caller whose entries depend on a value it just read (a surface that states the one field the chosen row reads) would otherwise write one call per combination; both build the same proposed carrier and produce the same canonical record.
Why: G1 (one validator) and G4 (each entry states what it does). Paying: G8 - `fromValues` exists for C++ callers and for child composition; a caller that has tokens keeps the name entry.
Boundary: the instance entry's history record has empty arguments; its values are the fields the caller filled.

2.8 **A malformed invocation is not a command failure**: argument grammar errors answer `CommandStatus::InvalidArguments` before the command is instantiated. A name that does not resolve is the same caller error and answers `InvalidArguments` at every entry (F12), so a host maps the status once instead of re-checking the registry. The CLI maps that status to its usage exit code, the console prints the usage, and nothing enters history or fires `executing` / `executed`.
Why: G4 (the failure mode must say what failed) and G6 (one error vocabulary across entries). Paying: G10 - one more `CommandStatus` value is a source-compatible change and rides the same plugin-ABI batch.
Boundary: `Failed` keeps meaning "the body ran and reported failure" (a disabled command included); a command body never produces `InvalidArguments`, and neither does an unresolvable name reach a body.

2.9 **The declaration is registration data**: `Command::parameterSets()` and `Command::outputs()` are static tables read once by the registration probe and cached together in `CommandInfo`, like flags and requirements; listing, help and completion read the cache and never instantiate a command.
Why: G11 (a listing must be cheap and debuggable) and G5 (one cache, one reader). Paying: G10 - the cache grows; a declaration is immutable for the process lifetime.
Boundary: a registration with an invalid declaration is refused loudly (C11); a dynamic condition stays in `availability()`.

2.10 **Result-to-input is composition through child commands and their declared outputs**: a parent runs a registered child with `CommandExecutionContext::executeChild(name, args)`, reads the values the child declared (F15) and passes what it needs through its own typed values. `CommandResult::data()` is business data for a host, never an argument channel and never a declared output.
Why: G8 (no consumer asks for a text pipeline today) and G1 (one way to compose, one way to name a result). Paying: G8 - a text pipeline (`a | b`) is backlog (T9); a C++ parent must exist for the composition.
Boundary: an object result (a document, view or id) reaches the next command as a T4 object parameter or as a stable id in a typed value, never through `data()` or through an output.

2.11 **Prompting is a property of the entry, not of the process**: `CommandAvailabilityContext::interactive` says whether input is *possible*; two entries treat that as permission to ask - the text entry and a GUI command item - and both now ask through one host-abstracted seam, `UserIO::readInputAsync()`, whose visual implementation is the generated form (`CommandParameterDialog`, F16) and whose console implementation prompts item by item. The visual collector is MODELESS and occupies the same single interaction slot as every other read: a second collection while one is open answers no arguments, and host shutdown releases the waiter. The generated form is an OWNED WINDOW of the main window that showed it (`MainWindow::current()`), so it is never a primary window: closing the main window still ends the application, and destroying the window destroys the form (6.13). The COLLECTOR, not the caller's thread, decides how a visual host asks: a collection requested from a worker has its show posted to the application thread and resumes the caller with the answer, so a command that asks after a worker hop meets the same form a click meets; a host with no event loop to show it on answers `nullopt` instead of waiting for an answer nobody could give (6.16). The GUI ENTRY is thread-agnostic for the same reason: `gui::executeCommandFromUi()` closes the Backstage and resolves the target before it asks, so a call that arrives on a worker is posted to the application thread and returns - one form, whichever thread started the command. One helper owns that rule (`postedToApplicationThread()` in `CommandTarget.cpp`): an entry hands over its own call, and the posted call re-enters the entry from its first line, so a second entry cannot copy the block and drift (`G1`, `G6`). The GUI item no longer calls the form builder itself or runs a nested event loop. The programmatic name entry (C++, macro replay) and the instance entry never prompt.
Why: G4 (a programmatic call must not block on a terminal) and G3 (a script reads the same flow every run). Paying: G6 - the entries have different prompt behaviour; the entry matrix (F12) is the one place that states it. G1/G6 - one collector (`readInputAsync`) instead of "console asks in dispatch, GUI builds its own dialog", so a host states only how to ask, not a second grammar.
Boundary: the console and the CLI REPL prompt; the programmatic name entry and the instance entry never do (`InvalidArguments` for a missing required value); a GUI item asks where the command declares parameters OR a form is registered for it (2.22), and an otherwise undeclared command keeps asking through `UserIO` itself. Both prompting entries refuse a new command while the INTERACTION SLOT is busy - the console reports it in `onLineEntered()`, and `executeCommandFromUi()` asks `UserIO::hasPendingInput()` for ribbon and Backstage clicks - so a second click cannot start a command whose own read would be refused by the single slot. "The slot is busy", not "a command is running": a command that merely runs touches no interaction, and the serialization gate alone decides what may run beside it (`ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`), so a view/file command stays clickable while a document task runs. The collector returns the arguments to APPEND (discriminant + `--name value`), which the caller merges and the one validator checks; `readInputAsync` never validates or builds a record of its own.

2.12 **One command line is bounded; per-parameter bounds are not**: the text typed into the text entry and the argument text a programmatic carrier holds (tokens or value spellings summed; the command name is not counted) is at most `kMaxCommandLineLength` (8192) characters. A longer one is refused in the dispatch funnel as `InvalidArguments` before the command is instantiated, and the text entry refuses the raw line before splitting it; one line bound covers any single argument, so no per-parameter rule exists.
Why: G10 (the framework carries the text and must cost it) and G8 (no command needs a tighter bound today). Paying: G4 - a declared command's canonical record can be longer than the input line, because the declaration adds `--name ` prefixes and defaults.
Boundary: the token count is not bounded separately; an undeclared command receives its tokens unchanged unless their text exceeds the bound, and with the history's entry-count cap the kept history text is bounded with it.

2.13 **A result value is declared before it is produced**: `Command::outputs()` names each value the command may produce and the `CommandValue` kind it holds; the body sets one with `CommandResult::setOutput()`, and the framework checks every produced value where the result is reported - one funnel, so the caller, the `executed` event and the history see the same checked result. An undeclared name, a value of another kind, a value with no content, and an invalid declaration turn the result into `Failed` with the problem, replacing the body's own status and message; an absent declared output is legal and reads as `std::nullopt`.
Why: G4 (a value a parent reads must mean what its declaration says) and G11 (a command contradicting its own contract is located where the contradiction is, not at the parent's `any_cast`).
Paying: G6 - an output is checked against its kind exactly, while a typed parameter value may widen an integer to a number: a parameter has two authors (the caller and the declaration), an output has one, so a mismatch there is the command's own two halves disagreeing. G10 - `CommandResult` grows by the value table, so its layout is part of the plugin ABI.
Boundary: `data()` stays the opaque host payload (C12). The declaration IS cached beside the parameter sets (`CommandInfo::outputs`, `CommandManager::commandOutputs()`): help and the machine-readable listing name an output's shape before a run, and the run-time check still reads the instance's own table. The two readers are the generated help and the `--json` result document (`app-vntest-cli.md` F5), which is the consumer the cache was waiting for. A record or a list is a SHAPE of the declaration, not a kind (`D21`): the leaf kinds stay closed, `CommandValue` holds ONE sequence alternative for both, and the `list_*` commands are the consumers that declare one (`app-vntest-cli.md` §2.13).

2.14 **A path's direction is picker policy, not a value kind**: `CommandParameterKind::File` names any path token; whether the file must already exist is `CommandParameter::require_existing` (default `true`), stated beside `extensions`. A host reads it to choose a save dialog over an open one, to set `FileReadOptions::require_existing` when prompting, and to say `output file` in the usage line; dispatch, token conversion, typed-value conversion, completion and the output check never read it, because a path is a `String` value either way.
Why: G1 - the kind states what a token converts to, and a path the command reads and one it writes convert to the same thing; a second enumerator (`OutputFile`) repeated the `File` case in four of its six switch branches. G4 - a name that says "output" while the value, the conversion and the validation are identical to `File` claims a distinction the vocabulary does not have. G5 - the policy sits beside `extensions`, the other fact only a picker reads.
Boundary: the field states DIRECTION and nothing else. Overwrite confirmation, the dialog itself and every existence check belong to the host; the framework never enforces it, exactly like `extensions`. A path with no picker (a declared output) carries no direction: an output's kind is just the value's kind.

2.15 **The GUI asks through a form generated from the declaration, and the form keeps no grammar of its own**: a command-bearing control runs its command through `gui::executeCommandFromUi()`, which collects the declaration through `UserIO::readInputAsync()` (2.11); the visual implementation shows one modeless `gui::CommandParameterDialog` built from that declaration - one row per parameter, captioned by its `label` (falling back to its description, then its name), pre-filled from its default, with the description as the placeholder where the field has one and as the tooltip of the caption and editor on every kind of row, edited by the widget its kind names - and the caller resumes with the answer to dispatch as the text entry's record: the set discriminant followed by `--name value`, validated by the same function every other carrier goes through. The form is the ONE builder and it never dispatches: `askModeless(handler)` shows the widgets and answers once, while `VisualUserIO` owns the form, releases the interaction slot and dispatches the command. A GUI item and a host-abstracted collection therefore produce one form, not two. While the form is up the console input line is not an answer to it (the form answers through its own widgets), but a typed command is refused with a warning instead of being dispatched: the command's own read would then be refused by the same interaction slot, and a failure three steps away from the cause is worse than saying so at the input line.
Why: G1 (one declaration, one grammar) and G5 (the product states defaults and bounds, the framework states the widget). Paying: G8 - the form is a framework batch that landed for a product's ribbon (`meshstudio` M7) and is SDK surface besides; G10 - the values leave as `CommandValue::toString()` spellings, so a number the widget holds and the number the command reads are the same double.
Boundary: the form is a READER of the declaration, never a second one - it does not parse a command line, and the only rule it enforces itself is "a required field was left blank", because that field is the one place that knows it was. Bounds and business rules stay in the command body and come back as `InvalidArguments` from dispatch. A parameter the user left empty is OMITTED, not sent as empty text, so an absent optional parameter still reads `std::nullopt`; a numeric editor always holds a value and therefore always sends one.

2.16 **A spelling is readable, not merely replayable**: the canonical record starts with the set discriminant, and `CommandArguments::setName()` answers that same fact as a typed read, so a command whose sets are separate spellings (`export stl out.x` / `export ply out.y`) reads WHICH spelling ran instead of comparing `tokens()[0]` itself. Dispatch fills it; it is empty for an undeclared command and for a set that declares no name.
Why: G4 - the discriminant is a fact of the call, and a command that sniffs its own first token relies on an unwritten convention. G12 - the record states the fact instead of every body re-deriving it.
Boundary: this is a READ of the record, never a second declaration, and it changes no validation. A set stays a complete spelling (§4.2 `CommandParameterSet`): the GUI's set drop-down rebuilds the rows from the chosen set, so a parameter one spelling does not have never appears under another one.

2.17 **Which parameter set a call names has one answer**: `selectParameterSet(sets, argument_tokens)` returns the set index and the number of tokens its discriminant consumed - an explicit discriminant first (case-insensitive, the first argument token only), then the default set, then the only set; a typed call brings no tokens and therefore gets the default (or only) set. Dispatch's validator and the console completer both call this one function instead of each reading the rule out of the declaration.
Why: G1 (one question, one answer - the completer's own copy of the rule could drift from the validator's) and G5 (completion reads the declaration's rule where it is owned instead of mirroring dispatch).
Paying: G8 - one more function, with two consumers today, both in the tree. G6 - the rule is one function, so a change to it cannot reach dispatch and miss completion. It is mechanism, so it is declared beside the validator rather than in the SDK (2.19).
Boundary: it SELECTS; it never validates a parameter, fills a default or builds a record. Completion passes the words completed so far and never the word being typed, which is what keeps a half-typed discriminant a candidate instead of a selection.

2.18 **The words of an argument list are one reading against the declaration**: `CommandArgumentReading(set, argument_tokens)` walks the tokens once with the declared grammar - `--` ends option parsing, `--name value` / `--name=value` / `-s value` name a parameter and borrow the next token as its value, a token starting like a negative number is a positional value while the awaited position reads numbers, and every other token is a positional value - and answers what the line already says: the words it spells (`words()`), which parameters they provide (`isProvided()`), which position is next (`nextPositional()`), which value the line still owes (`awaitedParameter()`), and whether an option is still an option (`isOptionParsingOpen()`). Dispatch converts the value tokens and refuses the first illegal word; console completion asks the same reading, so neither side walks the tokens by a rule of its own.
Why: G1 - the grammar existed twice, so every rule added to the parser (`--`, the negative-number rule, "a positional word fills its slot and is not offered again as an option") had to be mirrored by hand in the completer, and a stale mirror offered a suggestion the parser would refuse. G5 - the rule is asked where the declaration states it instead of being copied beside it. G12 - the concept has a name and an owner: `CommandArgumentReading` in the framework's own `CommandGrammar.hpp`, implemented in `CommandGrammar.cpp`.
Paying: G10 - one walk per keystroke over a line of a few tokens, copying no declaration table; dispatch already walked the same tokens. G8 does not apply: no capability is added - two existing walks become one.
Boundary: the reading CLASSIFIES; it never converts a value, fills a default, builds a record or refuses a call. Its walk is deliberately forgiving (an unknown option, a missing value and a word past the last position are reported in the word and the walk continues), because completion works on lines the validator rejects; dispatch stops at the first such word. The refusal sentences and their order stay the validator's, which is why a word carries facts (no value token, unknown name, duplicate) rather than messages.

2.19 **The SDK states what an author declares and implements; the operations on a declaration are mechanism**: `Command.hpp` is the execution contract a command author implements (flags, requirements, availability, result, context, the `Command` base), `CommandDeclaration.hpp` the vocabulary an author declares and a host reads back (`CommandParameterKind`, `CommandParameter`, `CommandParameterSet`, `CommandOutput`), `CommandArguments.hpp` the carrier; the six operations on a declaration - whether it is well formed (`declarationProblem`), which set a call names (`selectParameterSet`), the words a token list spells (`CommandArgumentReading`), whether typed values fit (`checkArguments`), the generated usage (`commandUsageText`) and the generated help (`commandHelpText`) - are declared in the private `CommandGrammar.hpp` and implemented in `CommandGrammar.cpp`, so a header names one owner and its translation unit holds the code; a host reaches the two it could want through `CommandManager::commandUsage()` / `commandAvailability()`.
Why: G1 and G5 - each header answers one question for one consumer, and the parser's types stop being authoring vocabulary, because a command body never parses a line (dispatch already did) and no host supplies one to select from. G12 - the boundary states the architecture: the SDK shows what a command IS, the private header shows what the framework DOES with it. G6 - `declarationProblem` is asked by BOTH registration paths (a command's `parameterSets()` at registration, a document type's `creation` at `registerType()`), so a table one entry accepts cannot be refused by the other.
Paying: G8 and G4 - four names left the SDK; they had no caller outside appfw, and the symbols stay exported for the module's own tests (`CliResult.hpp` is the same pattern), so no layout and no exported name changed. A plugin that called one would no longer compile; none in the tree does, and a consumer that needs one says so as a backlog item rather than receiving a name by accident. That export is a LINK fact, not an SDK promise: on Windows a declaration without `VN_APPFW_API` is an unresolved external at a test's link, while on Linux the macro expands to nothing and the omission is invisible - so `scripts/check_export_annotations.py` checks every out-of-line declaration of the private headers the tests include (`CommandGrammar.hpp`, `CommandLineToken.hpp`, `CommandResultText.hpp`, `cli/CliListing.hpp`, `cli/CliResult.hpp`), and
`TextConstraint.hpp` states why it carries none (only the module includes it).
Boundary: a name enters the SDK because a consumer OUTSIDE appfw needs it. What a declaration CONTAINS is public (a generated form, a completion cache and a listing each store a `CommandParameterSet`); what the framework COMPUTES from it is not.

2.20 **"May this run?" is a contract of its own, stated below the operation**: `CommandAvailability.hpp` holds the target a command would act on, the facts a candidate run is evaluated against (`CommandAvailabilityContext`), what a command declares about them (`CommandRequirements`), the answer (`CommandAvailability`, `CommandAvailabilityReason`), the surface's presentation choice (`CommandRefusalPolicy`) and the one factory, `CommandAvailability.cpp` implements them, and `Command.hpp` holds the operation - flags, status, result, the execution context and the `Command` base, implemented by `Command.cpp` alone - and includes the first header, because a command implements both halves and the execution context carries the admission it was let in with.
Why: G1 and G5 - the two questions have different readers and different times: a surface asks availability BEFORE it offers or starts a command and never runs it, while the operation runs once and reports; every mature command system separates the same two acts (COM `IOleCommandTarget::QueryStatus` beside `Exec`, MFC `ON_UPDATE_COMMAND_UI` beside the command handler, WPF `ICommand::CanExecute` beside `Execute`, Blender `Operator.poll()` beside `execute()`, and VS Code stating enablement as a `when` clause on the contribution rather than inside the command). G2 and G10 - the dependency points one way, so a ribbon header that needs only the refusal policy and the requirements stops including the execution contract and its coroutine `Task`; the seam follows a consumer, not a line count.
Paying: G8 - no capability is added; the types keep their names, layouts and exported symbols, so the plugin ABI does not move and this is a source-level re-home. G4 - `CommandTarget` lives in the lower header although it is the subject of BOTH halves; a type both need must sit below both, and forward-declaring it in `Command.hpp` would make the operation's own signatures unreadable to save a file boundary.
Boundary: availability is a QUERY and holds no run state - no cancellation, no arguments, no progress. The execution context carries the admission VALUE it was let in with (`admission()`), so a body cannot re-ask a question whose answer may have moved; the declared half stays `CommandRequirements::evaluate()` and the dynamic half stays the command's `availability()` override.

2.21 **One collection request, and it carries the dispatch target**: `UserIO::readInputAsync(const CommandInputRequest&)` is appended after the three-parameter one (and after every earlier virtual, so the slots an older host compiled against keep their indices). `CommandInputRequest` carries `command` (canonical), `title`, `sets` (what to ask) and `target` (the document and view the dispatch resolved), and both prompting entries - the GUI item and the console dispatcher - build one. It is a request object rather than a fourth parameter because the four facts are one ask (`G12`), not because a fifth is expected; the three-parameter overload stays as the forwarder a host or a worker thread still reaches (`VisualUserIO` forwards it into the request with an empty target, the console keeps prompting through it).
Why: `G4` and `G10` - the three loose parameters cannot carry the document a dynamic choice list is a fact of, and a form that resolved `MainWindow::current()` for itself would answer "what is current when the form shows" instead of "what the dispatch resolved", which is the unwritten convention `G4` forbids. An appended virtual keeps every existing slot index, so a host built against the older header keeps its override.
Paying: `G2` and `G10` - every `UserIO` consumer now includes the availability vocabulary (a lower header with no coroutine), and the request borrows its declaration: the caller keeps `sets` alive until the returned task completes, and a form copies what it keeps.
Boundary: the request BORROWS; the target's layers may all be null (the console dispatcher resolves none). A form opened for one target keeps describing that target even if the user switches tabs meanwhile - the dispatch it answers also goes there, the same rule `CommandTarget` states for an awaiting command.

2.22 **A product's form presents the command's input; the declaration is still the grammar**: `gui::CommandInputForm` is a `Window` with one virtual, `askModeless(AnswerHandler)`, that answers the call's `CommandArguments` (or nothing on cancel). A product registers a factory for one command in `GuiApplication::commandInputFormRegistry()` (a `gui::CommandInputFormRegistry`, a sibling of the view registry, keyed by the canonical name); `VisualUserIO` asks it first and falls back to the generated `gui::CommandParameterDialog`, which is itself a `CommandInputForm`. `executeCommandFromUi()` resolves the canonical name once (`CommandManager::canonicalName()`), puts the target in the request, and asks a form even when the declaration is empty when one is registered. A form reads the declaration and the target, presents only the parameters the request names and leaves the rest absent; dispatch validates, fills defaults and canonicalizes exactly as it does for any call.
Why: `G1` and `G12` - two descriptions of "what this command accepts" drift the moment one changes, and the CLI and help read the declaration, so a form is a READER, not a second grammar. `G5` - "which form presents this command" is a fact of the host's UI, so a plugin registers it where it registers its views. `G8` - the consumer exists today (`robotstudio`'s `add_link`, whose parent list is a fact of the open definition). `G9` - one table with a fallback means a form is an addition, never a requirement.
Paying: `G10` - a `std::function` registered by a plugin points into that plugin's code, so the plugin removes its rows in `unload()`; the registry owns the factories and never the forms, and one form is created per read. `G8` - there is no layout/field framework behind this: a form is the product's own widget, with no palette, preview hook or wizard state.
Boundary: a form never mutates a document, dispatches, or reports the command's outcome; the one check it may make itself is "a required field was left blank". GUI only - a headless host has no table and the console never consults one. The collector owns the form for one read, dismisses it (closing its widget directly, never through a product's own close gate), and a cancellation may end a read on another thread, so the form is released where Qt may destroy a widget (the next read or the collector's destruction), never inline from the cancellation.

2.23 **A prompt's facts are fields, and the target supplies the candidates**: `CommandParameter` gained `label` - a word for the row's caption, while `description` stays the sentence (the field's placeholder where it has one, and the row's tooltip for every kind of editor) - and `names_object` - the value is the NAME of one of the open document's own objects, so a host may offer those names instead of asking for text. A `names_object` value stays a `String`: the kind states what a token converts to and validates as (`D14`), and "where a form gets the candidates" is a prompt fact, which is why it sits beside `require_existing` instead of becoming a `Reference` kind (`D20`). The candidates are the one thing a HOST adds to a form: `CommandParameterDialog::objectNames()` answers them, the base answers none, and a `names_object` row whose host names none is a text field - the console's own answer to the same declaration.
Why: `G1` and `G4` - "which names may this value take" is asked of the document that owns them, once, and every form reads that answer instead of matching a parameter's NAME in a switch of its own (which is how two product forms used to decide a parent row). `G9` - a command that names an object states the fact and gets the row, so a new create verb needs no form code at all. `G8` is met by consumers in the tree: four `robotstudio` commands register the form today, and a dozen more declare the fact for the rows a form would draw.
Paying: `G10` - the hook is asked once per rebuild on the application thread, while the read that built the form is alive; `CommandParameter` grew two fields, so every declared table (which crosses the plugin boundary by value) is rebuilt with its reader.
Boundary: the framework never checks a name against the document; the command resolves it and refuses one the document does not carry. An OPTIONAL `names_object` row offers the dialog's `(Not set)` entry - the same entry an unset `Choice` already has - and sends nothing when it is chosen, while a REQUIRED one starts unchosen: the declaration states no default name, so preselecting the list's first object would answer a name no user picked. The form names no rule of its own: the rule ("empty is the world frame", "empty uses the selection") stays the command's, stated in the description the row shows as its tooltip.

2.24 **A parameter's value domain is declared beside its kind and checked where every carrier meets**: `CommandParameter::constraint` states a text length, a whole-value pattern or a numeric interval; `detail::constraintProblem` refuses the first supplied value that does not fit, inside `detail::assembleCall` — after conversion, before defaults and the missing report — and `detail::parameterExpectation` renders the admitted values into the usage line and every refusal sentence; `declarationProblem` refuses a declaration that contradicts its kind or its default. `appfw-command-constraints.md` owns the model, the names and the arguments.
Why: `G1` and `G4` — the same question ("what may this value be") had three answers: a type name in the usage, a sentence inside `description`, and a generated widget opened at the whole numeric range, while every command body restated its own rule (`ratio ∈ (0,1]` in two meshstudio commands, an empty-name check in each robotstudio create and rename command).
Paying: `G10` — `CommandParameter` widens, so the plugin ABI moved to 32u; `G7` — dispatch absorbs one check that commands used to write.
Boundary: a rule that needs the open document, a sibling parameter or the algorithm is not a constraint; it stays in the body (or the product's kit) and returns `InvalidArguments` from there (2.15, 2.10). A constraint never decides availability (2.20) and never appears in the canonical record (2.4).

2.25 **A result is words and values, and ONE renderer shows both**: `CommandResult` answers in two halves - `message` is the command's own WORDS about this run ("No document is current", the help a console command prints) and `outputs` is its DATA (the declared values, a record or a list of them). Rendering belongs to the HOST, through ONE function both hosts call: `commandResultText(result, declared, columns)` (the private headers `CommandResultText.hpp` / `TextTable.hpp`, 2.19) prints the message and then each declared output in DECLARATION order by the shape the declaration states - a leaf as `name: value`, a record as `name:` plus one `field: value` line per field, a list of records as a table whose headers are the declared field names, a list of leaves as one item per line. The HOST states the medium's width in display columns - the CLI asks its terminal (`ConsoleUserIO::terminalColumns()`: `TIOCGWINSZ` / `GetConsoleScreenBufferInfo`, then `COLUMNS`, then the documented default 80, which keeps a pipe's or a CI log's output deterministic), the GUI console panel states its fixed font's advance over its viewport - and the renderer never guesses it (`G14`: a width is the medium's fact). A column joins the table while it fits that budget; the first column is the row's identity and is always kept, and a value that does not fit (or is not a leaf) prints as an indented `field: value` under its row - where a note line may still exceed the width and is the medium's to wrap, because it carries no alignment to protect. The last table column is written without padding, so no text line ends in spaces; an EMPTY list renders nothing at all, because "none" is a WORD and the command says it in `message`. The declaration is read BEFORE the run (`CommandManager::commandOutputs()` for a name, `CommandManager::commandOutputsForLine()` for the console's line) and passed in, so a result is rendered with the declaration it was produced under even if a plugin unloads meanwhile. The two hosts add only their own chrome: the CLI (`cliResultText`) prefixes one English status line when a failed run says nothing and picks stdout or stderr; the console panel prefixes a translated sentence and picks its colours. A command therefore never paints its ANSWER: it sets `message`, declares `outputs` and leaves the layout alone; `UserIO::putString` is the channel for output that is NOT the result (a live note a command streams while it runs) and `clear` is a rendering request a host may honour.
Why: `G1` - one answer shown by two hosts must be one rendering, and two partial renderers answered one question (the CLI printed the message and leaf outputs, the panel the message only, and a listing painted its own table). `G4` - a command cannot know a console's width, its columns or whether the run is `--json`, so a layout it chooses is a promise it cannot keep; the host states the width it has and the renderer decides only what fits it. `G14` - a width is a fact of the medium at print time, not of the renderer or the declaration. `G12` - both hosts are appfw's own translation units, so the renderer is a private header (2.19), not SDK surface.
Paying: `G6` - the table is generic, so a bespoke line is lost: the plugin listing no longer brackets a display name, the current document is no longer marked `*`, and a 1/0 flag column reads `1` (6.18). `G10` - one renderer instead of one per host; a cell's width is counted in display columns, so an East Asian row aligns with an ASCII one, and the medium's width is asked once per printed result (one ioctl on the CLI, one font/viewport read in the panel), never per cell.
Boundary: the WORDS stay the command's (`message`); the framework never invents a sentence about a run, and a host's status sentence is the host's. The LABELS stay the declaration's (a field's name, a kind's label), and a value's spelling is its declared kind's, never a translated word. The declaration decides the columns and their order; the host decides width, colour and stream - a renderer given a width never invents a narrower one, and an unknown width uses the documented fallback rather than a guessed policy. Text renders one table level: a sequence inside a table cell has no text form and stays machine-only. A fire-and-forget run is not rendered at all: `presentCommandResult()` says the status sentence only, because the caller that could read a table has already dropped the result.

2.26 **A command document has one vocabulary, one renderer and one owner per document**: every machine name a consumer reads - `success`, `point3d`, `record`, `needs-document`, `undoable`, `console`, `widgets` - is an SDK function in `CommandDocumentVocabulary.hpp` (`commandStatusName()`, `commandParameterKindName()`, `commandShapeKindName()`, `commandAvailabilityReasonName()`, `commandFlagNames()`, `hostKindName()`, `hostCapabilityNames()`) beside `kCommandDocumentSchema`, the one number both command documents state. A word only a front end's own document carries is not here: a plugin's `state`, `domain` and `scope` are facts of the plugin model and are named on `PluginManager.hpp` (`pluginStateName()`, `pluginDomainName()`, `pluginScopeName()`), so the next surface that lists a plugin reads them instead of copying them. The Qt rendering of a value or a shape is private (`CommandJsonValue.hpp`): `valueJson()` reads a leaf in its declared kind, `shapeDeclarationJson()` renders what a command DECLARED, `shapeValueJson()` what the run PRODUCED, so the two sides of the contract sit in one file rather than one per document. Each document still assembles itself: the result in `JsonCommandOutputSerializer::serialize()`, the declaration listing in `CliListingJson.cpp`, the version line in `CliHelp.cpp`; the console front end owns layout and states no vocabulary of its own.
Why: `G1` - one spelling for one fact, and the shape's declaration no longer rendered in the console's file while its value is rendered in a shared one; a word kept by a renderer is a copy waiting to drift. `G4` - the names are the published contract (`schema`), so the extension point that WRITES a document (`ICommandOutputSerializer`, 4.7) must be able to read them; withholding them would make a plugin copy the spelling and answer one question twice across a module boundary. `G13`/`G14` decide where each half lives: a name is a fact of the document (or, for a plugin, of the model) and lives beside it, while laying out a column or a node is host mechanism and names Qt, which the SDK never does. `G6` - one word per concept: the SDK already says `Name` for a stable machine spelling (`standardCategoryName()`, `pluginStateName()`) and `Label` for translated text, while `token` is a word of a command LINE (`CommandArguments::tokens()`, `CommandLineToken.hpp`).
Paying: `G8` - the vocabulary is public before an out-of-tree format exists, because the seam it serves is already public and a document's words are the part a plugin cannot derive; it is not speculative, because each name spells a field these documents already published (`schema` 1), and the front end's private copy is deleted rather than duplicated. The rendering stays private, so the SDK grows by names, not by a format.
Boundary: a front end's own documents (the plugin listing, the version object) carry their own shape and number and are not command documents; the schema number versions the names only, so a document that adds a field without touching a name keeps it. A leaf's name IS its kind's name, so a scalar output's document did not change when shapes arrived.

2.27 **A source is a parameter kind with its own parse invariant and prompt**: `CommandParameterKind::Source` names a parameter whose value is the canonical `scheme:address` text of a `DocumentSource` (`appfw-document-model.md` 2.9). Both converters (`convertToken()` and `detail::convertTypedValue()`) require a text `sourceFromText()` accepts, the same way `File` and `Directory` require a non-empty path; `Source` takes no constraint (its grammar is the converter's) and `parameterExpectation()` words it `source`. `extensions` and `require_existing` remain picker policy read only by the prompt; the generated prompt calls `UserIO::askSourceAsync(prompt, SourceReadOptions)`, whose base implementation delegates to the local file picker (`askFileAsync()`) and answers `fileSource(chosen)`, while a host with a medium chooser overrides it. The typed and token entries stay one validator: a text with no scheme (no colon) is refused before the command is built, and a bare Windows path (`C:\dir\a.stl`) parses as the scheme `C` with the rest as its address, so the open command refuses that unsupported scheme with its own sentence (`appfw-document-model.md` `N11`).
Why: `G1` and `G4` - an open door must carry a location, not a path, and the declaration is the one owner of the value's grammar (`sourceFromText()`) and its prompt (`askSourceAsync()`). The rejected `Reference` kind (`D20`) differed from `String` only by its prompt; `Source` differs in the value's parse invariant and therefore belongs with `File`/`Choice` as a kind. `G7` - the base `UserIO` implementation keeps the one existing medium working without a product change; `G8` - the provider registry is not built until a non-file medium exists.
Boundary: the value stays text in `CommandValue` (no sequence or extra arm); `File`/`Directory` remain local paths and `String` remains plain text. The prompt's options are picker facts, not validation; a scheme the command does not accept is refused by the command body with a sentence. `UserIO::askSourceAsync()` is the prompt seam a host overrides for another medium (`appfw-userio.md` F3).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Tokenising text | `tokenizeCommandLine()`: whitespace separated, double quotes group, backslashes follow the Windows C runtime rules | landed |
| F2 | Passing arguments | every entry hands one `CommandArguments` to the execution frame; `context.arguments()` is read-only | landed |
| F3 | History and events | `args_record` and `executing` / `executed` carry the same canonical arguments | landed |
| F4 | The text entry and the empty line | `executeCommandLineAsync()` is the only DISPATCH entry that tokenises (`splitCommandLine()` in `CommandArguments.hpp` is the whole-line reading it and `commandOutputsForLine()` share); an empty line is refused before dispatch | landed |
| F7 | Declared parameters | one table per command drives parsing, defaults and refusal | landed (T1) |
| F8 | Parameter sets | a discriminant plus one parameter table per set, one set marked default | landed (T6) |
| F9 | Typed values | `fromValues` plus `value<T>()`; defaults filled at dispatch | landed (T1) |
| F10 | Generated prompts | the text entry asks for missing required parameters through `UserIO` | landed (T3) |
| F11 | Help and completion | usage and parameter completion generated from the cached declaration | landed (T2) |
| F12 | Invocation entries | one matrix of prompts, record and status; `InvalidArguments` | landed (T1) |
| F13 | Child command arguments | `executeChild(name, args)` joins the parent chain | landed (T7) |
| F14 | Command line length bound | one command line / argument text is at most 8192 characters; a longer one is `InvalidArguments` | landed (T5) |
| F15 | Declared outputs | `Command::outputs()` names each result value and its kind; every produced value is checked at the report funnel | landed (T8) |
| F16 | GUI parameter form | a command item asks for the declared parameters through a form built from the declaration (`label` as the caption, `description` as the placeholder or tooltip, and a `names_object` row listing the target's own names through `objectNames()`), then dispatches the answer | landed (T18) |
| F17 | Product input forms | a product registers its own form for a command (which may read the dispatch target); the collector prefers it over the generated form | landed (T19) |
| F18 | Command output formats | `ICommandOutputSerializer` writes a whole result as one document; the manager registers them by the format's own name, for hosts that select a result document | landed (T22) |

### 3.1.1 F1 Tokenising text

- **Behaviour**: `tokenizeCommandLine(line)` returns the token list; `""` is one empty token; an unterminated quote runs to the end of the line.
- **Constraints** (C1): it only splits words and never interprets option semantics; a backslash escapes only immediately before a quote, so `C:\dir\file` is kept as it is.
- **Requirements** (R1): the quoting rules match the process `argv` (Windows C runtime); every text source shares one implementation.
- **Acceptance** (T1): `CommandArgumentsTest.*`.
- **Caveat** (N1): the dialect is part of the contract; changing it changes what every macro and script means.

### 3.1.2 F2 Passing arguments

- **Behaviour**: every entry builds one `CommandArguments` and puts it into the execution frame; a command reads it through `CommandExecutionContext::arguments()`. A declared command receives canonical tokens plus typed values (F7, F9); an undeclared command receives exactly the tokens it was given.
- **Constraints** (C2): value semantics, immutable while the execution runs; arguments are never written into the command object; the instance entry carries no parsed arguments.
- **Requirements** (R2): an empty argument list is not nullptr; the command may read it on any thread it resumes on.
- **Acceptance** (T2): `CommandArgumentsManagerTest.ArgumentsReachTheCommandThroughTheNameEntry`, `InstanceEntryCarriesNoArguments`.
- **Caveat** (N2): a command that wants fields binds them into a local structure at the top of `execute()`; the framework does not do it for it.

### 3.1.3 F3 History and events

- **Behaviour**: `CommandHistoryEntry::args_record` and the two event parameters carry `args.toString()`.
- **Constraints** (C3): what is recorded is the canonical form, not the user's original input; execution, events and history agree.
- **Requirements** (R3): `tokenizeCommandLine(args_record)` yields the tokens the command saw; for a declared command, parsing them yields the same values.
- **Acceptance** (T3): `HistoryRecordsTheReplayableInvocation`, `EventsCarryTheSameArgumentsAsTheExecution`.
- **Caveat** (N3): the kept invocation text is bounded by the command-line bound (F14) and the history's entry count.

### 3.1.4 F4 The text entry and the empty line

- **Behaviour**: `executeCommandLineAsync(line)` tokenises and takes the first token as the name; with no token it returns `Failed`.
- **Constraints** (C4): this is the only place that calls the tokeniser; an empty line creates no instance, enters no history and fires no event.
- **Requirements** (R4): the console ignores an empty line before calling; every other host gets an explicit `Failed`.
- **Acceptance** (T4): `EmptyLineIsRefusedBeforeAnythingRuns`.
- **Caveat**: console completion offers a command's argument words only where its declaration says what they are; an undeclared command completes its name and nothing after it (F11).

### 3.1.7 F7 Declared parameters

- **Behaviour**: `Command::parameterSets()` returns one or more parameter tables (F8 for several). For the selected set, dispatch consumes named tokens (`--name value`, `--name=value`, `-s value`), assigns the remaining tokens to slots with a `position` in declaration order, validates required / kind / choices, fills defaults for absent optional parameters, and builds `CommandArguments` with canonical tokens and typed values.
- **Constraints** (C7, C8, C10, C11): the declaration is the grammar; a command reads values, never re-parses; a present-but-wrong token is refused, never re-prompted; the canonical form is deterministic.
- **Requirements** (R7, R8): tokens and values that denote the same call produce the same canonical record; defaults are filled on both declared carriers.
- **Acceptance** (T7): `DeclaredParametersFillDefaultsAndCanonicalize`, `NamedAndShortFormsAreEquivalentToPositional`, `NegativeNumbersAreValuesForNumericPositions`, `DoubleDashEndsOptionParsing`, `InvalidInvocationsNeverCreateACommand`.
- **Caveat** (N4): one canonical record per execution, whatever carrier built it.

### 3.1.8 F8 Parameter sets

- **Behaviour**: a set is a discriminant token plus its own parameter table; `is_default` marks the one set a call without a discriminant uses (a single unnamed set is the implicit default). The first token selects a set case-insensitively through `selectParameterSet()` (2.17), the same function dispatch validation and console completion use; naming the default set is optional and does not change the record; in the text entry, when no set is default, the discriminant is the first thing asked for. `test_createbox` marks `size` default, so a bare `test_createbox` asks for that set's values instead of asking which mode first.
- **Constraints** (C6, C10): at most one default set; a second discriminant is `InvalidArguments`; a set's parameters are validated independently.
- **Requirements** (R6): each set fixes its token count and kinds; both sets converge on one result.
- **Acceptance** (T8): `ParameterSetDiscriminantSelectsTheSpelling`, `TheDefaultSetNameIsOptionalAndNotRecorded`, `CommandSetSelectionTest.DiscriminantDefaultAndOnlySet`, and the console cases `test_createbox 10 20 30` / `size ...` / `corners ...`.
- **Caveat**: a parameter name may repeat across sets; it is unique only within one set.

### 3.1.9 F9 Typed values

- **Behaviour**: `CommandArguments::fromValues({{u8"length", 10.0}, ...})` builds proposed values; dispatch validates them with the same function as tokens, fills defaults, and the command reads them with `value<T>()`.
- **Constraints** (C7): values only for a declared command; an unknown name, a kind mismatch or a missing required value is `InvalidArguments`.
- **Requirements** (R8, R11): defaults applied; `value<T>()` returns `std::nullopt` when the parameter is absent, and `T` must match the declared kind.
- **Acceptance** (T9).
- **Caveat** (N4): a typed call and an equivalent text call record the same canonical text.

### 3.1.10 F10 Generated prompts

- **Behaviour**: for the text entry only, when `CommandAvailabilityContext::interactive` is true, dispatch asks `UserIO` for each missing required parameter in declaration order, using its description as the prompt and its kind to pick the call (`askDoubleAsync`, `askIntAsync`, `askStringAsync`, `askPoint3dAsync`, `askFileAsync`, `askDirectoryAsync`, `askSourceAsync`); choices are listed in the prompt, and an absent optional parameter is filled from its default instead of being asked for. A `File` parameter asks with the read options the declaration states: `require_existing` is the parameter's own field (2.14), and `extensions` becomes the picker's filter, so a path the command writes opens a save dialog and one it reads demands an existing file. A `Source` parameter asks through `UserIO::askSourceAsync()`, whose base implementation uses the local file picker with the same options and answers a `file:` source (2.27). The answers are appended as canonical `--name value` tokens and the call is validated once more, so one validator decides.
- **Constraints** (C9): only missing required values are asked for; a present-but-wrong token is never re-prompted; a wrong prompt answer is `InvalidArguments` rather than a second question; every other entry refuses instead of asking.
- **Requirements** (R5): a generated prompt is the framework's for a declared command; an undeclared command keeps asking itself.
- **Acceptance** (T10): `TheProgrammaticEntryRefusesMissingParametersInsteadOfAsking` (non-interactive path); the interactive order and the cancellation path are the console cases of T8 (`test_createbox 10` asks for two, then Enter at a prompt cancels).
- **Caveat** (N6): a prompt answer is a normal value from then on - it enters the canonical form and a replay never asks again.

### 3.1.11 F11 Help and completion

- **Behaviour**: `CommandManager` answers `commandUsage(name)` and `commandParameters(name)` from the registration cache, and the free `commandUsageText(name, sets)` is the one generator of a usage line. `--help` / `-h` as the first argument token answers the generated HELP with `Success` instead of running the command, for declared and undeclared commands alike; `--` before the token makes it an ordinary value. `help [command]` is answered by the NAME entry (`executeNamedCommand()`): the generated help of the named command, or the command index without a name - a host query, not a registry entry, so it never instantiates a command, enters no history, works before anything is registered, and a command actually registered as `help` keeps the name and runs. Both entries, and the CLI's help for a command, call `commandHelpText()`: the usage block leads, then the description and one section per non-empty group (`arguments:`, `options:`, `outputs:`), with every row using the same spelling `commandUsageText()` produces. `list-commands` prints the generated usage per command (a block line in the text form, a `usage` field in the JSON document, which also carries the declared `parameter_sets` and `outputs`). The console completer offers, at the first argument word, the other named spellings of a command that declares several parameter sets (never the default one: that set is already selected and naming it changes nothing), each with its set's description as the popup text; from the second word on it offers the selected parameter set's `--name` / `-s` spellings (minus the parameters the line already provides, plus the reserved `--help`), a Choice parameter's declared values at its value position, and filesystem paths for File and Directory parameters (a directory keeps a trailing separator so the next word descends); a suggestion holding a separator is inserted quoted; the set and the word state it completes under are `selectParameterSet()`'s and `CommandArgumentReading`'s (2.17, 2.18), so a suggestion is produced under the rule dispatch will validate with. Acceptance never runs anything: Tab, and a click on a suggestion in the popup, complete the highlighted candidate into the input line - a completed command name ends its word with a space so the next keystroke starts its arguments and the popup then offers that command's options, while accepting a word suggestion builds the line instead of submitting it. Tab recomputes the candidates from the line when the popup is closed (Escape dismisses it), and Enter runs the line exactly as typed - it never applies a highlighted candidate, so a half-typed name is not silently turned into a different command.
- **Constraints** (C11, C13): `--help` / `-h` are reserved and cannot be declared; usage is generated, never hand-written.
- **Requirements** (R9): every listing, help and completion path reads `CommandInfo::parameter_sets` and never instantiates a command.
- **Acceptance** (T13): `CommandUsageIsGeneratedFromTheCachedDeclaration`, `HelpTokenAnswersTheUsageWithoutRunningTheCommand`, `HelpLineAnswersTheUsageOrTheIndex`, `HelpPathsNeverInstantiateACommand`, `CliApplicationTest.CommandListPrintsGeneratedUsage`; `CommandCompleterTest.*`, `UserIOTest.HelpAnswersTheGeneratedUsageOnTheConsole`, `UserIOTest.ConsoleTabCompletesTheCommandIntoTheLine`, `UserIOTest.EscapeClosesThePopupAndTabStillCompletes`, `UserIOTest.ClickingASuggestionFillsTheLineInsteadOfRunningIt` and `UserIOTest.EnterRunsTheLineAsTypedWhileThePopupIsOpen`.

### 3.1.12 F12 Invocation entries and error classification

| Entry | Carries | Validates | Prompts | Record |
| --- | --- | --- | --- | --- |
| console / REPL text `executeCommandLineAsync()` | tokens | yes | if `context.interactive` | canonical |
| C++ name entry / CLI REPL dispatcher | tokens | yes | no | canonical |
| C++ typed `fromValues` | values | yes | no | canonical |
| GUI item `executeCommandFromUi()` | tokens (built by the registered or generated form) | yes | yes, through the registered or generated form | canonical |
| ribbon / shortcut / macro | tokens | yes | no | canonical |
| C++ instance / `executeChild(unique_ptr)` | fields | no (C7) | no | empty arguments |

- **Constraints** (C8, C9): a malformed invocation is `InvalidArguments` before the command exists; only the text entry and the GUI form ask.
- **Requirements** (R10): the CLI maps `InvalidArguments` to exit 2, `Failed` to 1, `NotApplicable` to 3 and `Cancelled` to 130.
- **Acceptance** (T11, T12): the classification and the instance-entry warning.
- **Caveat** (N5): an instance-entry execution records empty arguments.

### 3.1.13 F13 Child command arguments

- **Behaviour**: `CommandExecutionContext::executeChild(name, args)` is appended at the end of the vtable (after `arguments()`, so older slots keep their indices); the child is created through the registry, joins the parent chain, is validated like any name entry, and its result is returned to the parent.
  A parent passes typed values (`CommandArguments::fromValues`) or tokens; both go through the same validator, so the child reads the canonical record and converted values with defaults filled instead of parsing text the parent formatted.
- **Constraints** (C7): no prompting; a child's `InvalidArguments` reaches the parent unchanged, and validation happens before the child's factory runs.
- **Requirements** (R3): the child appears in history and events under its own name, with the canonical record; the same nesting budget (`maxChainDepth()`) bounds every child shape.
- **Acceptance** (T14).
- **Caveat**: an unregistered child still uses the instance overload, which is not validated.

### 3.1.14 F14 Command line length bound

- **Behaviour**: the text typed into the text entry, and the argument text a programmatic carrier holds (token sizes or value spellings summed; the command name is not counted), is at most `kMaxCommandLineLength` (8192, `CommandArguments.hpp`) characters. A longer line answers `InvalidArguments` before the command is instantiated: the dispatch funnel adds the generated usage, and the text entry refuses the raw line through `splitCommandLine()`, which applies the bound before it tokenises, so it reports the problem without usage. Declared and undeclared commands are treated alike; the token/parameter count is not bounded separately.
- **Constraints** (C8, C14): the refusal happens in the dispatch funnel and, for the raw line, before tokenising; nothing enters history or fires `executing` / `executed`.
- **Requirements** (R3, R12): one line bound covers any single argument; a declared command's canonical record goes past it only by the declaration's own `--name ` prefixes and defaults.
- **Acceptance** (T16).
- **Caveat**: the bound measures the INPUT text, not the canonical record; a generated prompt's answer is added to the argument text and the line is checked again before it joins the record, but that half shares the interactive path's untested status (§9.2).

### 3.1.15 F15 Declared outputs

- **Behaviour**: `Command::outputs()` declares `{name, shape}` entries, each shape a leaf kind, a record of named shapes or a list of one shape; the body sets a value with `CommandResult::setOutput(name, value)` and a parent or a host reads it with `result.output<T>(name)` or iterates `result.outputs()`. The manager checks every produced value against the declaration in `report()`, the one funnel every run's result passes through - top-level, child and instance entries alike, cancellation reports included - before the result reaches the caller, the `executed` event and the history. A declared output may be absent from a result; absence reads as `std::nullopt`, and a `Failed` or `Cancelled` result keeps the values it did produce - the part a cancelled run got through - checked like any other.
- **Behaviour, shaped values**: a record is an ordered field table, so its value holds one item per field in declaration order and a list holds any number of items of its one element shape; the check recurses, and its refusal names the position (`output 'rows' item 2 field 'state' is declared text but produced an integer`). The field names belong to the declaration, never to the value, so one sequence storage serves both. The generated help renders the shape (`rows: a list of a record of 5 fields`) and the machine listing states its fields; the human result text prints a leaf only, because a sequence has no token spelling and its table is a presentation.
- **Behaviour, rendering**: only the HOST shows a result (2.25, C16), through `commandResultText()`: the message, then every declared output by the shape the declaration states (a leaf line, a record's fields, a list of records as a table of the declared field names). A table carries no name line above it - its header row is the declared field names, so the block starts there - while a leaf (`name: value`) and a record (`name:` plus its fields) keep their name, which is the only label such a value has; the name is a machine identity (`rows`) that no translation reaches, so it is not a heading a reader needs. The CLI's `cliResultText` adds its own status sentence and stream choice; the console panel adds its colours and a translated sentence. The registered `json` serializer writes one document, and `--json` switches the human channel off (`app-vntest-cli.md` 2.8). A command that prints its own answer duplicates it in text mode (`show_help` did, and 6.17 records it), so prose travels in `message` and data in `outputs`.
- **Constraints** (C15): a declaration name is one token and unique in the table; a leaf is never `Choice`; a record declares at least one field, each uniquely named with a declaration name, and a list declares exactly one element shape; a produced value fits the shape exactly - a record its field count and every field, a list every item - and a shape the command contradicts turns its result into `Failed` with the problem, replacing the body's status and message.
- **Requirements** (R13): the check runs once per run, whatever the entry; a registered command with an invalid output declaration is refused at registration, and an unregistered instance fails its first execution; `data()` is neither consulted nor replaced.
- **Acceptance** (T17).
- **Caveat**: a parent that returns a child's result unchanged accepts the child's outputs into its own result, so it must declare them too (§6.9); the history keeps status and message only, never the outputs.

### 3.1.16 F16 GUI parameter form

- **Behaviour**: `gui::executeCommandFromUi(name)` is the entry a command-bearing control (ribbon button, ribbon action, Backstage item) uses. It resolves the target at dispatch, reads the declaration from the registration cache, and - when that declaration is non-empty - awaits `UserIO::readInputAsync()`, whose visual implementation opens a MODELess `gui::CommandParameterDialog` built from it - an owned window of `MainWindow::current()` (never a primary window, 6.13) -: one row per parameter of the chosen set, captioned by the parameter's `label` (falling back to its description, then its name), its description becoming the field's placeholder when a `label` states the caption and the caption/editor's tooltip for every kind of row, pre-filled from `default_value` written with `CommandValue::toString()`, and edited by the widget its kind names - text for `String`, a whole-number field for `Integer`, a number field for `Double`, an `x,y,z` field for `Point3d`, a drop-down of the declared `choices` for `Choice`, and a path field with a Browse button for `File` and `Directory` - a `File` whose `require_existing` is false opens a SAVE dialog, because the command writes that path. Several parameter sets put a set drop-down above the rows and rebuild them from the chosen set's declaration. Accepting produces the text entry's record - the discriminant unless the set is the default one, then `--name value` in declaration order - and the continuation dispatches it; cancelling, closing the form, or another read already occupying the interaction slot dispatches nothing, and a command that declares nothing is dispatched without a form. The click returns while the form is up; the main window stays interactive and `UserIO::cancelPendingInput()` closes the form and releases the waiter.
- **Constraints** (C9, C10): the form adds no grammar - it neither parses a command line nor converts values by its own rule; the one check it makes itself is that a required field is not blank, because the field is what knows. An empty optional field is omitted, so absence still reads `std::nullopt`; a Choice with no default carries an explicit "not set" entry for the same reason.
- **Requirements** (R9): the declaration is read through `commandParameters()`, so showing the form instantiates nothing; the values a click sends are exactly the values `askStringAsync`-style prompts and the CLI produce.
- **Acceptance** (T18).
- **Caveat**: a whole-number editor always holds a value, so an optional `Integer` is sent with the number it shows; declare a default when "absent" has to stay expressible (N7). A path row's dialog filter comes from the declaration (`extensions`), and a row with no extension list still offers every file. A parameter that only applies to some modes is expressed as a parameter SET, not as a hidden row: `meshstudio`'s `export` declares one spelling per format, so the set drop-down IS the format picker and a spelling never shows an option it would ignore.
# 3.1.17 F17 Product input forms

- **Behaviour**: `gui::CommandInputForm` is a `Window` with one virtual, `askModeless(AnswerHandler)`, that shows itself modelessly and answers once: the call's `CommandArguments` (discriminant unless the default set, then `--name value` pairs) or `std::nullopt` on cancel or close. A product registers a `Factory` for one command's canonical name in `GuiApplication::commandInputFormRegistry()` (`registerForm()`, `unregisterForm()`, `hasForm()`, `createForm()`); a duplicate, an empty name and a null factory are refused, and a factory that throws or answers null falls back to the generated dialog. `VisualUserIO::readInputAsync(const CommandInputRequest&)` resolves the form on the application thread - the registered one first, the generated `CommandParameterDialog` otherwise - and the three-parameter overload forwards into it with an empty target. `gui::executeCommandFromUi(name)` resolves the canonical name once (`CommandManager::canonicalName()`), passes the command's whole declaration and the dispatch target, and asks a form even when the declaration is empty when one is registered; a command with neither a declaration nor a form is dispatched directly. The console dispatcher builds the same request from inside the dispatch, so it carries the target it is dispatching to as well as the still-missing subset - a form opened mid-call presents the same subject as the call - and no console ever consults the table.
- **Constraints** (C16, C17, C18): a form is a presentation - no grammar, no validation beyond a blank required field, no document write, no dispatch; every value it sends is one the user saw; an omitted parameter stays absent. The table is GUI-only, application-thread-only, keyed by canonical name, and refuses a duplicate. The request borrows its declaration.
- **A form may be the generated one, extended**: `CommandParameterDialog` is not final, so a product that differs from it only in where a value's candidates come from derives from it and overrides `objectNames()` (2.23) - the rows, the tokens, the blank-required refusal and the one-answer path stay the framework's. Rebuilding them in the product is the second grammar this feature exists to prevent (`G1`, `G7`).
- **Requirements** (R14, R15, R16): a form is optional (every command still runs from the declaration in the console, the CLI and the programmatic entries); a plugin removes every registered row in `unload()`; a form receives the dispatch target, never "the current document at show time".
- **Acceptance** (T19): `CommandInputFormRegistryTest.ADuplicateIsRefusedAndUnregisterRestoresTheFallback`, `GuiTest.ARegisteredFormAnswersThroughTheCollectorAndSeesTheTarget`, `GuiTest.AFallingBackFactoryUsesTheGeneratedForm`, `GuiTest.AFormIsAskedForACommandWithoutADeclaration`; `robotstudio`'s `ProductInputForm` - the generated dialog plus the open document's names - is the worked consumer, and `CommandParameterDialogTest.ANamedObjectRowOffersTheNamesTheTargetStates` drives the hook it overrides.
- **Caveat**: a form that re-implements a command's rule, or supplies a value the user never saw, forks the rule the declaration and the command body own (N8, §6.11, §6.15). The form's initial row may NAME the command's rule in its placeholder and prefill a choice the user can change; that is presenting a default, not inventing one. An installed `robotstudio` definition always has a base link (`deviceKinds()` creates `base`), so the product's form never meets a zero-link definition.

### 3.1.18 F18 Command output formats

- **Behaviour**: `Command::outputs()` says WHAT a result carries; an output format says how the WHOLE result - status, message and every declared output - is written as one document. `ICommandOutputSerializer` (`ICommandOutputSerializer.hpp`) states three things: `name()` (the format's lowercase token, the registry key), `description()` (one line for `list_cmd_formats`) and `serialize(result, declared)`. `CommandManager` owns the table: `registerCommandOutputSerializer()` takes the instance and reads the name from it, refusing an empty or taken name and a null serializer, stamps the row with `registrationOwner()` and caches the description; `commandOutputSerializer(name)` lends it out for a render; `unregisterCommandOutputSerializer(name)` removes a plugin's row; `commandOutputSerializers()` answers the listing rows. The built-in `JsonCommandOutputSerializer` is registered by the manager's constructor - it must answer in a run that loaded no plugin - and prints exactly the `{schema, status, message, outputs[]}` document the standalone action `--result-format json` and the framework renderer share.
- **Constraints** (C19): a format is PURE and STATELESS - no environment, clock, file, translation or viewport is read, and the same result and declaration produce the same bytes; whatever a format needs (a template pattern) is state of the registered instance, not of a call. One format has one name, and the name is the object's.
- **Requirements** (R17): a registration is attributed like a command, so a plugin removes its formats in `unload()`; a framework built-in cannot be removed; an unknown format name is refused before the command runs, naming what is installed; the CLI has no one-shot command-result format flag (`exec` was removed, and queries use their own `--json`).
- **Acceptance** (T22): `CommandOutputSerializerTest.*` (the built-in present, registration refusals, the listing row, removal, the built-in's protection), `CommandDocumentVocabularyTest.*` (the tokens and the shape's outer node); `CliResultTest.BuiltInResultFormatDelegatesToTheJsonSerializer`, `CliOptionsTest.AQueryTakesJsonOnly`, `CliTest` query documents.
- **Caveat**: a format is a DOCUMENT, not a layout: a console's table, its width and its colours stay with the host, which is why `format()` takes no width (2.25, N10). A query action (`list-commands`, `list-plugins`, `version`) prints its own one document, which is not a command result; `--json` is a query's one spelling, while standalone actions select a machine document with `--result-format` (N11). The tokens a format writes come from `CommandDocumentVocabulary.hpp`, and both command documents state `kCommandDocumentSchema` (2.26), so a format that spells its own `status` values would be the second answer this page forbids.

##
## 4. Public Interface

### 4.1 `CommandArguments` / tokenising

| Interface | Contract |
| --- | --- |
| `tokenizeCommandLine(const String&)` | pure function, tokenises; one dialect |
| `splitCommandLine(const String&)` / `CommandLineSplitResult` | a whole line as an ENTRY reads it: `kMaxCommandLineLength` applied first, then the tokens, with the reason a line yields none (`Split` / `Empty` / `TooLong`) |
| `kMaxCommandLineLength` | the line bound (C14 / F14), applied before any split |
| `CommandArguments::tokens()/size()/empty()/operator[]` | a read-only view of the tokens |
| `CommandArguments::values()` | the converted values, in declaration order |
| `CommandArguments::toString()` | canonical text (C10); the inverse of the tokeniser |
| `value<T>()` | one typed read of a declared parameter, `std::nullopt` when absent or of another kind |
| `fromValues(...)` | proposed typed values for the name entry; dispatch validates them |

### 4.2 `Command` declaration

Declared in `CommandDeclaration.hpp`, the header of the declared vocabulary: what a command states about its arguments (`CommandParameter`, `CommandParameterSet`, `CommandParameterKind`) and its result values (`CommandOutput`). It is a header of its own because its readers - the registration cache, a generated form, a completion cache, a listing - never name a `Command`, and `Command.hpp` includes it, so a command author still writes one include (`G2`, `G5`). The operations on a declaration are framework mechanism and are not part of this surface (2.19).
| Interface | Contract |
| --- | --- |
| `parameterSets()` | virtual, appended after `execute()`; read once by the registration probe and cached |
| `outputs()` | virtual, appended after `parameterSets()`; read at the report funnel, validated at registration and cached in `CommandInfo` (2.13) |
| `CommandParameter` | name, short name, kind, position, required, default, description, label, choices, extensions, require_existing, names_object, constraint |
| `CommandParameterKind` | the closed kind set (`std::uint8_t` under the hood): what a token converts to and validates as; `Source` is the canonical `scheme:address` text (2.27) |
| `CommandParameterSet` | a discriminant, an `is_default` flag, a short description and one parameter table |
| `CommandOutput` | a name and the shape the produced value must fit exactly |
| `CommandShape` | a leaf kind, a record of named shapes, or a list of one shape; `leaf()` / `record()` / `list()` build one, and `Kind` is the node's discriminant |
| `CommandValue` | the closed typed value shared by parameters and outputs; one sequence alternative carries a declared record's fields or a list's items, and the declaration says which |

### 4.3 Availability and presentation

Declared in `CommandAvailability.hpp` and implemented in `CommandAvailability.cpp`: the "may this command run, here" contract (2.20). `Command.hpp` includes it, because `Command` implements the two declarations and the execution context carries the admission the run was let in with.

| Interface | Contract |
| --- | --- |
| `CommandTarget` | document / view / neither; references only, and what they can do is asked of the object itself |
| `CommandRequirements` | needs_document, needs_view, document_types, host_capabilities, interactive; `evaluate()` answers in a fixed order, first failure wins |
| `CommandAvailabilityContext` | application, target, host capabilities, interactive: the value one dispatch or one listing row is answered against |
| `CommandAvailability` / `CommandAvailabilityReason` | one reason is the whole answer; `None` is available and `isAvailable()` derives from it |
| `makeCommandAvailabilityContext(application, target)` | the one factory that reads the host facts, so a listing and a dispatch cannot disagree |
| `CommandRefusalPolicy` | a surface's choice - grey with the reason, hide, or leave it to its owner - for showing a refusal |

### 4.4 Entries

| Interface | Note |
| --- | --- |
| `executeCommandLineAsync(line, target)` | the text entry, the only tokenising and prompting point |
| `executeCommandAsync(name, args, target)` / `executeCommandAndWait(...)` / `executeDetached(...)` | the name entries, carrying arguments |
| `executeCommandAsync(Command*, target)` | the instance entry, taking no arguments and parsing nothing |
| `CommandExecutionContext::arguments()` | this execution's arguments, read-only |
| `CommandExecutionContext::executeChild(name)` / `executeChild(name, args)` | nested child by name, without or with arguments; the value shape is validated like any name entry |
| `gui::executeCommandFromUi(name)` | the GUI item entry: collects the declared parameters through `UserIO::readInputAsync()` and dispatches the answer from its continuation; cancelling dispatches nothing |
| `gui::CommandParameterDialog` | the form itself: `setDeclaration(title, sets)` then `askModeless(handler)` shows it and answers once on accept, cancel or close; the ONE builder the visual `readInputAsync()` owns, with no dispatch and no grammar of its own |
| `UserIO::readInputAsync(command, title, sets)` | the host-abstracted collector: answers the arguments to append (discriminant + `--name value`); the default prompts item by item (console), the visual implementation shows the form. The dispatcher and the GUI entry both go through it |
| `CommandArguments::setName()` | the typed read of the selected parameter set's spelling (2.16); empty for an undeclared command and for a set that declares no name |
| `CommandParameter::extensions` | a `File`, `Directory` or `Source` parameter's picker filter; display data, never a validation rule |
| `CommandParameter::require_existing` | whether a `File` path (or a `Source`'s file-medium prompt) must already exist: picker direction (save vs open) and usage wording; never a validation rule (2.14) |
| `CommandParameter::names_object` | whether the text names one of the OPEN document's own objects: a host offers those names instead of asking for text; display data, never a validation rule (2.23) |

### 4.5 Manager queries and the outcome

| Interface | Note |
| --- | --- |
| `commandRequirements` / `commandFlags` / `commandDescription` | existing single-name reads from the registration cache |
| `commandInfos` | listing; `CommandInfo` carries the cached `parameter_sets` and `outputs` |
| `commandParameters(name)` | the declared tables, read without instantiating; `nullopt` only for a name that does not resolve |
| `commandOutputs(name)` | the declared results, read without instantiating; the CLI's JSON renderer names an output's kind from it |
| `commandUsage(name)` | the generated usage text, read without instantiating |
| `CommandStatus` | gains `InvalidArguments`, mapped by the CLI to its usage exit code |
| `CommandResult` | `data()` stays an opaque host payload; `setOutput(name, value)` / `output<T>(name)` / `outputItems(name)` / `outputs()` are the declared channel, checked before a result leaves the manager |

### 4.6 Input requests and product forms

Declared in `CommandInputRequest.hpp` (the request and its two includes: `CommandDeclaration.hpp` for the sets, `CommandAvailability.hpp` for the target) and `gui/CommandInputForm.hpp` / `gui/CommandInputFormRegistry.hpp` (the form base and the host table). The request has a header of its own so a product form can name the value it is built from without pulling the host's whole interaction contract (`UserIO.hpp`) into a widget.

| Interface | Contract |
| --- | --- |
| `CommandInputRequest` | `command` (canonical), `title`, `sets` (what to ask; borrowed) and `target` (the resolved `CommandTarget`; layers may be null) |
| `UserIO::readInputAsync(const CommandInputRequest&)` | appended virtual; the default forwards to the three-parameter overload, so an older host keeps working |
| `gui::CommandInputForm` | abstract `Window`: `askModeless(AnswerHandler)` answers once - the call's arguments or `std::nullopt`; the collector owns it and dismisses it with `Window::close()` |
| `gui::CommandParameterDialog : gui::CommandInputForm` | the generated implementation; `setDeclaration(title, sets)` is its filler, and a product form derives from it and overrides `objectNames()` - the one fact a declaration cannot carry (2.23) |
| `gui::CommandInputFormRegistry` | `registerForm` / `unregisterForm` / `hasForm` / `createForm`; owns the factories, never the forms; a duplicate, empty name or null factory is refused |
| `GuiApplication::commandInputFormRegistry()` | the host table; a sibling of `viewRegistry()`, built with the application data so `createUserIO()` binds it |
| `VisualUserIO::setCommandInputFormRegistry(...)` | borrowed; bound by the application that created both, read only while collecting |
| `CommandManager::canonicalName(name)` | the canonical command name an alias resolves to, read without instantiating; `nullopt` for an unresolved name |

### 4.7 Command output formats

Declared in `ICommandOutputSerializer.hpp` (the interface and the row a listing reports). It is a header of its own because its signature names both `CommandResult` (`Command.hpp`) and `CommandOutput` (`CommandDeclaration.hpp`), and `Command.hpp` includes the latter - the format is the rendering side of the same declaration, not a second copy of it (`G2`).

| Interface | Contract |
| --- | --- |
| `ICommandOutputSerializer` | `name()` (the registry key; a lowercase token naming the FORMAT), `description()` (one line for `list_cmd_formats`) and `serialize(result, declared)` - the whole result as one document; pure and stateless (C19) |
| `CommandOutputSerializerInfo` | one listing row: `name`, `owner` (a plugin, or empty for the framework's) and the cached `description` |
| `CommandManager::registerCommandOutputSerializer(serializer)` | takes the instance, keys it by `serializer->name()`, refuses an empty/taken name or a null serializer, and stamps `registrationOwner()` |
| `CommandManager::unregisterCommandOutputSerializer(name)` | removes a plugin's row; a framework built-in is refused, a name nobody registered answers `false` |
| `CommandManager::commandOutputSerializer(name)` | the borrowed serializer of the named format, valid until it is unregistered (`nullptr` when the name is not registered) |
| `CommandManager::commandOutputSerializers()` | every row, sorted by name, for `list_cmd_formats` and a refusal that names what is installed |
| `PluginLoadContext::registerCommandOutputSerializer(serializer)` | the plugin-facing form: the owner tag is set around the call, like `registerCommand()` |

### 4.8 The document vocabulary

Declared in `CommandDocumentVocabulary.hpp`. It is public because `ICommandOutputSerializer` is: a plugin that writes a document reads the names instead of copying them, and the number it states is the schema a consumer branches on (2.26). A word here is a `Name` (stable, machine-facing); a `Label` is translated text (`ConfigStandard.hpp`), and `token` is a word of a command line - a different fact. A plugin's own facts are named on `PluginManager.hpp`, not here.

| Interface | Contract |
| --- | --- |
| `kCommandDocumentSchema` | the version both command documents state; a name is renamed only with a new number |
| `commandStatusName(CommandStatus)` | `success` / `failed` / `not_applicable` / `cancelled` / `invalid_arguments` |
| `commandParameterKindName(CommandParameterKind)` | `string` / `integer` / `double` / `point3d` / `file` / `directory` / `choice` / `source` |
| `commandShapeKindName(const CommandShape&)` | a leaf's kind name, or `record` / `list` for the outer node |
| `commandAvailabilityReasonName(CommandAvailabilityReason)` | `not-registered` / `disabled` / `needs-document` / `wrong-document-type` / `needs-view` / `missing-host-capability` / `not-interactive` / `not-applicable` / `unavailable`; empty for `None` |
| `commandFlagNames(CommandFlags)` | a row's execution characteristics: `undoable` / `exclusive` / `long-running`; a target requirement is not repeated here |
| `hostKindName(HostKind)` | `unspecified` / `desktop` / `console` / `server` / `test` |
| `hostCapabilityNames(HostCapability)` | the bits a mask sets: `widgets` / `render`; empty for `None` |

The Qt renderers (`detail::valueJson`, `detail::shapeDeclarationJson`, `detail::shapeValueJson`) are mechanism in `CommandJsonValue.hpp` and are not part of this surface.

## 5. Constraints, Requirements and Invariants

| # | Constraint |
| --- | --- |
| C16 | A form is a presentation: it answers the call's arguments and nothing else. It declares no kind, default, range or rule; it does not validate beyond a blank required field; it does not mutate a document, dispatch, or report an outcome. It presents only the parameters the request NAMES - the request says what to ask, and the dispatcher asks only what a call still lacks - and every value it sends is one the user saw in the form, so an omitted parameter stays absent and is supplied by the declaration's default or the command's own rule. The collector creates and destroys it for one read; it never deletes itself. A form may receive an empty target; it then answers null (the collector falls back) or presents only what needs none. |
| C17 | The input-form table is GUI-only, application-thread-only, keyed by the canonical command name, and refuses a duplicate. It is host data, not an operation on a declaration (2.19). A headless host has no table; the console never consults one. |
| C18 | The request borrows its declaration: the caller keeps it alive until the returned task completes, and a form copies what it keeps. |
| C1 | Tokenising is lexical only and interprets no options; a backslash escapes only immediately before a quote. |
| C2 | Arguments have value semantics and are immutable during execution; they are never written into the command object. |
| C3 | History and events record the canonical form. |
| C4 | An empty line is refused before dispatch. |
| C5 | A token that exists but cannot be converted is `InvalidArguments`, no second prompt; surplus and unknown tokens are refused. |
| C6 | A set's parameters fix the token count and kinds; the discriminant is the first token; a second discriminant is refused; exactly one unambiguous shorthand remains. |
| C7 | A declared command reads values through `CommandArguments` only; the instance entry bypasses parsing and fills no defaults. |
| C8 | Argument grammar errors are `InvalidArguments` before the command exists; a present-but-wrong token is never re-prompted. |
| C9 | Prompting happens only in two entries: `executeCommandLineAsync()` (only when `CommandAvailabilityContext::interactive`) and `gui::executeCommandFromUi()` (only where the command declares parameters); both ask through `UserIO::readInputAsync()`, whose visual implementation is the modeless generated form sharing the one interaction slot. A repeated entry is refused only while that SLOT is busy (`UserIO::hasPendingInput()`), never because some command merely runs. Any other entry answers `InvalidArguments` plus usage. |
| C10 | The canonical form is the discriminant (unless the default set) then `--name value` in declaration order; enum values use the declared spelling; an undeclared command records its tokens unchanged. |
| C11 | A declaration is validated at registration: names, short names and positions unique within a set; at most one default set; with several sets every non-default one names itself; a required parameter has no default; a default and every choice match the kind; a `Choice` declares unique, non-empty choices; `--help` / `-h` are reserved and may not be declared; a registration with an invalid declaration is refused. |
| C12 | A text pipeline is not part of this design. `CommandResult::data()` is an opaque host payload: never an argument channel and never a declared output (F15). |
| C13 | `--help` / `-h` as the first argument token answer the generated HELP with `Success` and never run the command; `--` before the token makes it an ordinary value. `help [command]` is answered by the NAME entry, never by a registry entry, and a registered `help` keeps the name. An unknown name (a command, a `help` target, a policy-excluded name) is `InvalidArguments`. |
| C14 | One command line is at most 8192 characters - the typed line, or the argument text a programmatic carrier holds (tokens / value spellings summed; the command name is not counted); a longer one is `InvalidArguments` in every entry, before the command is instantiated. Per-parameter and separate token-count bounds do not exist (D12). |
| C15 | An output declaration is a name that is one token, unique within the table, and a shape whose every leaf is a kind other than `Choice`, whose every record has at least one uniquely named field and whose every list has exactly one element shape. Every produced value carries a declared name and fits the declared shape exactly (a record's field count and every field, a list's every item), with a value in it; a result that breaks this - or a command whose declaration does - is reported as `Failed` with the problem, replacing the body's status and message. |
| C16 | A result reaches a person through `message` and `outputs` only: `message` is the command's words and `outputs` its data, and the HOST renders both (the CLI's text block or JSON document, the console panel's own text). A command that paints its answer through `UserIO::putString` produces a second answer on one surface and none on the other; `putString` is for output that is not the result, and `clear` is a rendering request. |
| C19 | An output format is pure and stateless: it reads no environment, clock, file, translation or viewport, and the same result and declaration produce the same bytes. Its name is the object's (`name()`), so a registration cannot rename it; a framework built-in cannot be removed. |
| C20 | A `Source` parameter's value is canonical `scheme:address` text: both converters require a text `sourceFromText()` accepts, the kind takes no constraint, and its prompt is `UserIO::askSourceAsync()` (the base implementation is the local file picker producing a `file:` source). |

| # | Requirement |
| --- | --- |
| R1 | Every text source shares the tokeniser and the dialect. |
| R2 | An empty argument list is an empty container; readable from any thread. |
| R3 | `toString()` round-trips identically; for a declared command, the canonical form parses back to the same values. |
| R4 | The console ignores an empty line; every other host gets `Failed`. |
| R5 | For a command with no declaration the prompts, their order and the semantic validation are the command's; for a declared command the framework generates them from the declaration (F10). |
| R6 | The mode fixes the token count and types; coordinates use the `askPoint3dAsync` syntax; both modes produce one result. |
| R7 | Tokens and values that denote the same call produce the same values and the same canonical text. |
| R8 | Defaults are filled at dispatch on both declared carriers; the instance entry fills none. |
| R9 | Listing, help and completion read the registration cache and never instantiate a command. |
| R10 | The CLI maps `InvalidArguments` to 2, `Failed` to 1, `NotApplicable` to 3 and `Cancelled` to 130; the mapping is explicit code. |
| R14 | A form is optional. Every command still runs from the declaration alone in the console, the CLI and the programmatic entries, and a command with no form keeps the generated form. |
| R15 | A plugin removes every form it registered in `unload()`, before its library goes away; the framework does not track owners. |
| R16 | A form receives the dispatch target, never "the current document at show time"; a command's target stays the one the dispatch resolved. |
| R11 | `value<T>()` returns `std::nullopt` when the parameter is absent and no default exists; `T` must match the declared kind. |
| R12 | The command-line bound is the framework's and covers the raw typed line and every programmatic carrier (declared, undeclared, typed, child); only the input text is bounded, not the canonical record's prefixes and defaults. |
| R13 | Declared outputs are checked once, where every execution reports its result, so the caller, the `executed` event and the history see the checked result; an absent declared output is legal; a registered command's invalid table is refused at registration and an unregistered instance's fails its first run. |
| R17 | An output format is registered under the name it states, attributed to `registrationOwner()` like a command, and removed by its plugin in `unload()`; an unknown format name is refused before the command runs, naming what is installed; the CLI has no one-shot command-result format flag. |

| # | Invariant |
| --- | --- |
| N1 | One execution has one argument list, destroyed with the frame when it ends. |
| N8 | One read, one form, one answer. A second read while one is open is refused before a form exists; cancellation and shutdown answer nothing. |
| N9 | The dispatcher's validator is the only judge of a call, whatever produced its arguments. |
| N2 | The name and the arguments travel separately; the name takes no token slot. |
| N3 | A non-default set's discriminant appears in the call record; the default set's does not, whether or not the caller typed it. |
| N4 | One execution has one canonical argument record, whichever carrier built it. |
| N5 | An instance-entry execution records empty arguments. |
| N6 | A prompt answer becomes a normal value: it enters the canonical form and a replay never asks again. |
| N7 | A form row that holds nothing is omitted from the call, not sent as empty text; a numeric row always holds a value and is always sent. |
| N10 | A format is a DOCUMENT, never a layout: it is given a result and its declaration, not a width, a colour or a status sentence, so the same format prints the same bytes in a terminal, a console panel or a pipeline. |
| N11 | Each query action (`list-commands`, `list-plugins`, `version`) has one document of its own, which is not a command result: `--json` is a query's one spelling, and `--result-format` is a standalone action option. The tokens a command document spells are `CommandDocumentVocabulary.hpp` (2.26), so a document reader learns one vocabulary whichever document it opened. |

## 6. Caveats and Traps

### 6.1 Treating arguments as command state

- How it fails: they are written into a member, so a second execution on the same instance reads the previous values, and concurrent executions race.
- How to detect it: a command is default-constructed by its factory and destroyed after it runs; the instance entry may reuse one pointer.
- How to prevent it: read `context.arguments()` only; bind fields at the top of `execute()` when they are wanted.

### 6.2 Every command carrying its own quoting rules

- How it fails: `"C:\Program Files\x"` is one token in one command and three in another.
- How to detect it: a second tokenising implementation is the signal.
- How to prevent it: tokenising may only call `tokenizeCommandLine()`.

### 6.3 Storing the original line instead of the canonical form

- How it fails: a replay depends on how the user happened to write the line, so a change of alias or quoting style cannot reproduce it.
- How to detect it: the string in a history entry differs from `toString()`.
- How to prevent it: record `toString()` only; if the original wording must be shown, keep it as a separate field that is not the replay source.

### 6.4 Running a declared command through the instance entry

- How it fails: the command reads `value<T>()`, finds nothing, and acts on defaults it never declared, because the instance entry neither parses nor fills defaults (C7).
- How to detect it: the manager reports the warning "declares parameters but was invoked by instance"; the history entry has empty arguments.
- How to prevent it: pass the child by name with typed values, or keep the command's data in its fields and declare no parameters.

### 6.5 Prompting from a programmatic entry

- How it fails: a C++ caller or macro replay entry that asks on a terminal nobody is watching makes a CI job hang instead of failing.
- How to detect it: the process is idle with no command running; the process was started with a pipe or `--non-interactive`.
- How to prevent it: prompt only in the text entry or the GUI form (C9); a programmatic missing parameter answers `InvalidArguments` with the usage.

### 6.6 A short option looking like a negative number

- How it fails: `-1.5` is read as a short option and the numeric parameter keeps waiting for its value.
- How to detect it: the usage error names `-1.5` as an unknown parameter.
- How to prevent it: the parser reads a token that starts with `-` and continues with a digit or `.` as a value when the awaited parameter's kind is numeric; a string parameter takes such a token after `--`.

### 6.7 `--` is reserved for declared commands

- How it fails: a declared command that wanted a literal `--` argument loses it, because the parser ends option parsing there (C10).
- How to detect it: the canonical form does not contain the token; the parameter is missing.
- How to prevent it: name the value with `--name --` or, for a positional string, put it before `--`; an undeclared command receives `--` as an ordinary token.

### 6.8 `value<T>()` with the wrong type versus a wrong token

- How it fails: a command asks for `value<int>()` on a `double` parameter and reads `std::nullopt`, which looks like "the user gave nothing".
- How to detect it: the declaration says `Double`, the call says `int`; no token can produce that pairing.
- How to prevent it: the command's `T` must match the declared kind (R11) - a programming error is not a `InvalidArguments`, it is a bug in the command.
- The same rule reads a child's result: `output<T>()` with the wrong `T` answers `std::nullopt`, so a `.value_or()` fallback hides the mismatch instead of failing.

### 6.9 Returning a child's result without declaring its outputs

- How it fails: the parent returns the child's `CommandResult` unchanged (the natural "forward the outcome" shape), so the result now carries the CHILD's values; the parent declares none of them, and the framework reports the parent's run as Failed with "output 'x' is not declared".
- How to detect it: the Failed message names the output the parent did not declare; the child's own run is unaffected.
- How to prevent it: declare the outputs the parent forwards (the demo parent does), or build the parent's own result and copy only the values it declares.

### 6.10 Writing a result into `data()` and expecting a parent to read it

- How it fails: `data()` is opaque and unchecked; the parent's `std::any_cast` either throws or reads nothing, and no declaration says what the value was.
- How to detect it: a parent that casts `data()`; the child's `outputs()` is empty although it produces a value.
- How to prevent it: declare the value (F15) and set it with `setOutput()`; keep `data()` for a host that owns the type it stores there.

### 6.11 A form that re-implements a command rule

- How it fails: the form computes "the parent is the selected link, else the base" itself and sends it explicitly; a later change to the command's fallback leaves two answers, and a script and a click disagree.
- How to detect it: the form's code names a rule the command documents; the command has the same branch.
- How to prevent it: the form's initial row names the rule and sends nothing; the command's rule runs (2.22).

### 6.12 A factory that outlives its plugin

- How it fails: a plugin is unloaded without `unregisterForm()`, the table keeps a `std::function` whose code is gone, and the next click jumps into an unmapped page.
- How to detect it: `hasForm()` still answers after `unload()`; a test unloads and asks.
- How to prevent it: `unload()` removes every row (R15); `robotstudio`'s `AddLinkForm` row is removed there.

### 6.13 A form that is nobody's child window

- How it fails: a form shown as a parentless top-level window is a PRIMARY window, so closing the main window does not end the application (`QApplication::quitOnLastWindowClosed` waits for every primary window with `Qt::WA_QuitOnClose`) and the form stays on screen over a window that is gone. The read also keeps the single interaction slot busy for a window nobody can answer.
- How to detect it: after the main window closes, `QApplication::topLevelWidgets()` still holds a visible `QDialog` and the process is alive; `UserIO::hasPendingInput()` stays true.
- How to prevent it: the generated dialog is constructed with `MainWindow::current()` as its owner - an owned window of the window that asked - and the collector clears `Qt::WA_QuitOnClose` on ANY form widget (a product form included), so a form is never a primary window. The wrapper and the widget it presents die together (`UIElement` ownership), so the collector releases the form only while its widget is alive (`arguments_form_alive`); deleting a wrapper the window already deleted is the one way this pair breaks.
- Residual: `QWidget::close()` on the owner does NOT hide a child window (Qt leaves owned windows to the window manager, and the offscreen test platform does not do it at all), so the form disappears when the application exits - the last primary window closing ends it, and the shutdown cancels the read and releases the form - not at the instant the owner is hidden. Destroying the window DOES destroy the form. `GuiTest.TheParameterFormIsAnOwnedWindowOfTheMainWindow` pins both facts.

### 6.14 A request's declaration used after the read

- How it fails: the form stores the `std::span` instead of copying the sets, and reads freed memory when it rebuilds its rows later.
- How to detect it: a form that rebuilds on a set change after the collector returned; a sanitizer build catches it.
- How to prevent it: copy at construction (C18).

### 6.15 A form that supplies what it never showed

- How it fails: the form computes a value itself (the selected link as the parent, an axis it reasoned about) and sends `--parent <x>`; the user never saw the choice, the CLI cannot reproduce the call, and a later change to the command's rule leaves two answers.
- How to detect it: the form's code constructs `CommandArguments` from values no row displays; the canonical record names a parameter the request's `sets` no form field carried.
- How to prevent it: an absent parameter is sent as absent (C16); the form's row may NAME the rule in its placeholder and prefill a choice the user CAN change, which is the difference between presenting a default and inventing one.

### 6.16 A collection whose surface follows the caller's thread

- How it fails: a command that needs interaction is started from a thread that is not the application thread (a body resumed on a worker after an IO read or a timer). A visual host that switched to the console's item-by-item prompts for that caller showed the same command in two surfaces depending on the caller's thread - and with no console panel bound it showed nothing, so the read waited for an answer nobody could give (`hasPendingInput()` stays true).
- How to detect it: a collection started from a worker leaves no `CommandParameterDialog` on screen (and no console prompt when the panel is unbound), or the read never ends while the application thread is idle.
- How to prevent it: the collector owns how a host asks (`VisualUserIO::readInputAsync`): it claims the one slot, has the show posted to the application thread when it is not already there, and resumes the caller with the answer; both GUI entries post themselves when they arrive on another thread through one helper (`postedToApplicationThread()`), whose posted call re-enters the entry from its first line - so the Backstage, the canonical name and the target all resolve on the application thread - and a host with no event loop to show the form on answers `std::nullopt` instead of waiting (also when the loop stops between the up-front check and the post: `showArgumentsForm()` reports that to `readArguments()`, which answers the read). Three tests pin it: `GuiTest.ACommandNeedingInteractionFromAWorkerShowsTheForm`, `GuiTest.AFormCommandStartedFromAWorkerAsksOnTheApplicationThread` and `GuiTest.AValuesCommandStartedFromAWorkerDispatchesOnTheApplicationThread` (T21).

### 6.17 A command that paints its answer and also declares it

- How it fails: `show_help` painted four lines of prose and declared the same text as a `help` output; the text run printed the four lines and then `help: Vine help ...` - the same fact twice - while a format run printed neither, because `--json` switches the human channel off.
- How to detect it: a text run shows one fact twice (a painted line and a `name: value` line, or a table and a record); a format run shows no human text although the command has something to say.
- How to prevent it: declare the DATA and leave the layout to the host (2.25, C16), put prose in `message`, and keep `putString` for output that is not the result. The shared renderer draws every shape, so a listing needs no painted table (`list_*`, `show_render_backends`) and a prose answer needs no declared value (`show_help`, `toggle_console_log`).

### 6.18 A generic table where the command used to compose its own line

- How it fails: a listing declares `rows` and the host draws the table, so the command can no longer phrase a row. The plugin listing loses its `name (display name) [state] version` composition (a display name equal to the name is now a repeated cell), `list_documents` loses the `*` that marked the current document, `list_commands` loses `[disabled]`, and a 1/0 flag column reads `1` where the line said something.
- How to detect it: a text run of a listing shows a flag as `1`, or two columns repeat the same word; a reader asks where a marker went.
- How to prevent it: say the fact the marker carried in a FIELD (the `current` column is the marker, `enabled` is the value) and read it where it matters; a product that needs a composed line renders its own panel from the declared data (F17) or answers a narrower question with better field names. Do not add a declaration field for "how to draw it" - that is the layout the host owns (2.25).

### 6.19 A table laid out for a width nobody measured

- How it fails: a renderer bakes in a fixed cell limit (40 was the first), so a 120-column terminal prints a tall result it had room to keep in one row, and a description's length alone changes the shape a listing prints; the other failure is the opposite - the producer emits the full table and lets the terminal wrap it, and the wrap point, chosen by total line width rather than by the table, breaks the column alignment the table existed for.
- How to detect it: the same declaration renders more lines than a wide terminal needs, or a row wraps at the terminal edge and its continuation no longer lines up with any column; a host that never asks its medium is the tell (`ConsoleUserIO::terminalColumns()`, `ConsolePanel::columns()`).
- How to prevent it: the medium states the budget and `TextTable.cpp` fits columns into it (2.25); an unknown width uses the documented default (80) so a pipe's or a CI log's output stays deterministic, and that default is a fallback, not a policy. The panel's fixed font is what makes its columns measurable at all - a proportional font would misalign space padding, and a fixed font whose CJK fallback is not two cells wide is the residual caveat recorded here.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | The manager setting values into command members | It needs reflection or dispatch on strings, and adds two new invariants: "an instance is used once" and "a half-initialised object must not run" (G4, G10). | none |
| D2 | A value type per argument kind (a full `any` / variant) on the carrier | Errors move to run time, and it fights the `ConfigManager` value model; tokens are all that is needed today - a declaration adds a closed `CommandValue` instead (G4, G1). | none |
| D3 | The tokeniser interpreting `--` and short options | Without a declaration there is no answer to "who owns the short name"; the tokeniser stays lexical and the parser (dispatch) interprets the declaration's grammar (G1, G4). | none |
| D4 | Inferring the variant from the token count (`0,0,0 10,10,10` vs `10 20 30`) | With an item missing it cannot say which form was meant, a replay cannot decide, and one optional parameter makes it ambiguous (G4). | none |
| D5 | Field-per-set declarations (a `set` name on every parameter, as PowerShell's `ParameterSetName`) | The same discriminant is written on every row, so a missing or duplicated set name is a per-row mistake; one table per set makes the set itself the unit and validation local (G1, G11). | none |
| D6 | Typed entry overloads `executeCommandAsync(name, values)` instead of one carrier with two builders | Two entry spellings to document, two dispatch paths to keep aligned, and two ABI slots; `CommandArguments::fromValues` plus the existing name entry keeps one flow (G4, G8). | none |
| D7 | A framework text pipeline (`a | b`) now | No consumer exists today (G8); reserving `|` changes the meaning of a token for every command (G4); defer to backlog T9 once T8 exists. | none |
| D8 | Serialising `CommandResult::data()` into argument values | `std::any` has no serialisation contract, so the result would be a half-protocol; only declared serialisable kinds may enter a canonical record (G4, G8). | none |
| D9 | Prompting on every interactive invocation (including programmatic entries) | A script would block on a terminal; the entry decides, and a non-prompting entry answers `InvalidArguments` (G3, G4). | none |
| D10 | `std::any` in a declaration's default value | The default would be unchecked until the first conversion and would widen the plugin ABI's vocabulary; a closed `CommandValue` keeps the kind checked at registration (G4, G10). | none |
| D11 | `help` as a command in the registry | It would appear in `list-commands`, add an entry to the disable preference and be unavailable before a host registers it; the host treats `help` itself and calls the generated usage (G6, G8). | none |
| D12 | Bounding each parameter separately (a declared `max_length`, or one bound per token) | One line bound already covers any single argument, and no command needs a tighter per-parameter policy today (G8); a declaration field would widen `CommandParameter`, change the plugin ABI and push a memory policy into every command (G7, G10). | none |
| D13 | Making `data()` the declared output channel (one declared kind for the single `std::any` payload) | The host payload and the composable contract answer different questions, one kind cannot name several values, and changing what `data()` means would break a host that keeps an opaque object there; declared outputs use the closed `CommandValue` vocabulary beside it (G1, G4). | none |
| D14 | A `CommandParameterKind` of its own for a path the command writes (`OutputFile`) | The two enumerators carried the same value, the same conversion and the same validation, and repeated each other in four of six switch branches; direction is picker policy, so it lives in `CommandParameter::require_existing` beside `extensions` (2.14, G1, G4). | none |
| D15 | The command opens its own window in `execute()` | The command must run headless (CLI, scripts, tests), so a widget in it breaks the layering (`G2`); the entry already asked the declaration, so the user would meet two forms (`G1`); the window would bypass the interaction slot, cancellation and shutdown (`G10`). | none |
| D16 | Dynamic `choices` on `CommandParameter` | The declaration is the process-lifetime grammar the CLI, help and completion read; a list that depends on the open document makes that grammar stateful and the CLI unable to answer it (`G1`, `G4`). | none |
| D17 | A product `UserIO` subclass carrying the forms | `UserIO` is the host's input channel, not a per-product type; the application creates it, so a product would have to replace the shell to reach it, and two products could not coexist (`G5`, `G7`). | none |
| D18 | A form registered per document type as well as per command | The form already receives the target and can branch; a second key would be a second lookup rule with no consumer (`G8`). | none |
| D19 | A form that validates its own fields | A second refusal path with its own wording, and a rule the declaration already states; the one validator is what makes a click and a script agree (`G1`, `G4`). | none |
| D20 | A `CommandParameterKind::Reference` for a value that names one of the target's objects | The enumerator would carry `String`'s value, conversion and validation and add only a prompt source, which is the shape `D14` already rejected for output paths: the fact belongs beside `require_existing` as `names_object`, and the candidate list belongs to the host's form (`objectNames()`), because the declaration cannot state it (2.23). | none |
| D21 | A `CommandParameterKind` per container shape (`Json`, `Rows`, `Object`) | It would repeat a leaf kind's value and conversion and add a check ("parses", "the fields match") that the result funnel cannot perform at this layer, so the declaration would promise what the framework does not check (`G4`). A container is a SHAPE the declaration carries - a record is an ordered field table, a list repeats one element shape - and the value adds one storage alternative beside the leaf kinds; `Point3d` stays a leaf because its token grammar and prompt are its own (`G1`, `G14`). Landed that way in plugin ABI 33u: `CommandShape` is the declaration half, `CommandValue`'s sequence is the storage half, and the `list_*` rows are the consumers. | none |
| D22 | A fixed cell-width limit inside the renderer (the first `kMaxCellWidth = 40`) | Width is the medium's fact (`G14`), and a constant makes the printed shape depend on a value's length (`G4`): a 41-column description left the table on a 200-column terminal, while a 39-column one stayed in a 60-column one. The host states its width instead, and the table fits that budget. | none |
| D23 | Emit the full table and let the terminal wrap it | The wrap point is decided by total line width, not by the table, so a wrapped row loses the column alignment that is the table's only reason to exist (`G1`): a producer cannot delegate alignment to a consumer that has no notion of columns. | none |
| D24 | Reading only the `COLUMNS` environment variable | Not exported by default shells, stale after a resize and absent in CI; the ioctl / WinAPI query comes first and `COLUMNS` is only a fallback (`G4`). | none |
| D25 | Marking "long" fields in the declaration so layout is content-independent | 6.18 already refuses "how to draw it" in the declaration (`G8`); the true discriminator is the medium's width, not a field's prose-ness. | none |
| D26 | Passing a pixel or glyph measure callback into the renderer | Both hosts can state a column count; a callback is a second mechanism with a lifetime cost and would let the output depend on a font (`G8`, `G10`). | none |
| D27 | A `--width` process option | A machine answer already has `--json`, and a flag would be a second authority over a width the medium already states (`G8`). | none |
| D28 | Truncating a cell with an ellipsis | It discards data (`G4`); a value that does not fit is printed under its row instead. | none |
| D29 | A `source` flag on a `String` parameter instead of `CommandParameterKind::Source` | A source text has a parse invariant both converters must enforce and a prompt that belongs to the kind, not just a different picker; a flag would leave a declaration able to state a source with no prompt rule (`G1`, `G4`). | `../decisions/ADR-2026-12-22-the-storage-medium-is-apart-from-the-type.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | tokenising: quotes, escapes, paths, an unterminated quote | `CommandArgumentsTest` |
| T2 | the three entries see one set of arguments; the instance entry sees none | `CommandArgumentsManagerTest` |
| T3 | history and events replay | `HistoryRecordsTheReplayableInvocation`, `EventsCarryTheSameArgumentsAsTheExecution` |
| T4 | an empty line runs nothing | `EmptyLineIsRefusedBeforeAnythingRuns` |
| T7 | declared parsing | `DeclaredParametersFillDefaultsAndCanonicalize`, `NamedAndShortFormsAreEquivalentToPositional`, `NegativeNumbersAreValuesForNumericPositions`, `DoubleDashEndsOptionParsing`, `InvalidInvocationsNeverCreateACommand` |
| T8 | parameter sets | `ParameterSetDiscriminantSelectsTheSpelling`, `TheDefaultSetNameIsOptionalAndNotRecorded`; console: `test_createbox 10 20 30` / `size ...` / `corners ...` |
| T9 | typed values | `TypedValuesReachTheCommandThroughTheSameValidator`, `TypedValuesOfTheWrongKindOrNameAreInvalidArguments`, `TypedValuesRequireADeclaration` |
| T10 | generated prompts | the base collector asks in declaration order (the name is the fallback prompt), routes each kind to its read, sends typed values as their spellings, omits a blank optional text, names a chosen non-default set and not the default one, cancels the whole collection on an unknown set or a cancelled prompt, and answers a request through a host that overrides only the older seam (evidence: `UserIOPromptTest.*`); the programmatic entry never asks (`TheProgrammaticEntryRefusesMissingParametersInsteadOfAsking`); console: `test_createbox` / `test_createbox 10` ask in declaration order |
| T11 | error classification | `InvalidInvocationsNeverCreateACommand` (no instance, no history entry, no event; `InvalidArguments` status) |
| T12 | instance entry | `InstanceEntryBypassesValidationAndFillsNoDefaults` (empty record, no defaults; the warning is in the log) |
| T13 | help, completion and listing | usage contains every set and parameter; the generated help adds the description and the `arguments:` / `options:` / `outputs:` sections; `--help` and `help <command>` answer the same text, exit 0, and never instantiate the command; `list-commands` prints signatures and its JSON document carries `parameter_sets` and `outputs`; the completer suggests options and enum values (evidence: `CommandUsageIsGeneratedFromTheCachedDeclaration`, `HelpTokenAnswersTheUsageWithoutRunningTheCommand`, `HelpLineAnswersTheUsageOrTheIndex`, `HelpPathsNeverInstantiateACommand`, `CommandArgumentsManagerTest.HelpLineAnswersTheUsageOrTheIndex`, `CliApplicationTest.CommandListPrintsGeneratedUsage`, `CliListingTest.CommandJsonCarriesRequirementsAndAvailability`, `CommandCompleterTest.*`, `UserIOTest.HelpAnswersTheGeneratedUsageOnTheConsole`) |
| T14 | child arguments | `executeChild(name, args)` joins the parent chain; the parent reads the result; a child's `InvalidArguments` stops the composition (evidence: `ChildTypedValuesValidateAgainstTheChildDeclaration`, `ChildTokenArgumentsAreParsedLikeTheTextEntry`, `ChildInvalidArgumentsReachesTheParentUnchanged`, `ChildRunsUnderItsOwnNameInHistoryAndEvents`, `TypedChildNestingIsBoundedByTheChainBudget`) |
| T15 | canonical round-trip | `TypedValuesReachTheCommandThroughTheSameValidator`, `TheCanonicalRecordReplaysToTheSameValues` |
| T16 | command line bound | a line of 8192 characters runs and 8193 answers `InvalidArguments`; a typed carrier whose value spellings sum to the bound behaves the same; an undeclared command is covered; the refused call builds no instance, fires no event and enters no history (evidence: `TheCommandLineBoundIsExact`, `ATypedCallObeysTheSameBound`, `AnUndeclaredCommandAlsoObeysTheCommandLineBound`, `AnOverLongCommandLineIsRefusedBeforeTheCommandExists`) |
| T17 | declared outputs | a produced value is read by its declared name and kind; an undeclared name, a wrong kind and a value without content fail the run, and the failed result is what the event and the history record; an absent output is legal; a repeated name keeps the last value; a cancelled run keeps the values it produced; an invalid declaration is refused at registration and fails an instance's first run; a parent reads a child's output and a forwarded one must be declared; a record and a list travel with their fields in order, a wrong field kind, a wrong field count and a leaf produced for a list each fail the run naming the position, and an invalid shape names the field it rejects; the human block is the HOST's rendering through `commandResultText()` - the message, then a leaf per declared leaf, a record as its fields, a list of records as a table of the declared headers (a wide cell under its row, an empty list nothing), never a second copy of a painted answer, and no human text at all in a format run (evidence: `CommandResultCarriesNamedOutputs`, `DeclaredOutputsTravelWithTheResult`, `AParentReadsAChildsDeclaredOutput`, `AnUndeclaredOutputFailsTheExecution`, `AnOutputOfTheWrongKindFailsTheExecution`, `AnAbsentDeclaredOutputIsNotAFailure`, `TheLastValueOfARepeatedOutputWins`, `OutputsOfACancelledRunAreKept`, `ADeclaredRecordAndListTravelWithTheResult`, `ARowOfTheWrongShapeFailsTheExecution`, `AnInvalidShapeNamesTheFieldItRejects`, `AnInvalidOutputDeclarationIsRefusedAtRegistration`, `AnInstanceWithAnInvalidOutputDeclarationFailsItsFirstRun`, `AForwardedChildOutputMustBeDeclaredByTheParent`, `CliResultTest.ResultTextPrintsTheMessageAndDeclaredOutputs`, `CliResultTest.ResultTextRendersADeclaredRecordAsItsFields`, `CliResultTest.ResultTextRendersAListOfRecordsAsATable`, `CliResultTest.ResultTextMovesALongCellUnderItsOwnRow`, `CliResultTest.ResultTextAlignsByDisplayWidthNotByBytes`, `CliResultTest.ResultTextRendersAnEmptyListAsNothing`, `UserIOTest.ADeclaredTableReachesTheConsolePanel`) |
| T18 | GUI parameter form | the form sends the declared defaults, sends what the user typed (a space stays inside one token), keeps itself open on a blank required field, omits an unset optional choice, names the chosen set's discriminant, and shows a labelled row's description as the tooltip of the caption and editor for every kind of row; a command item runs a declared command with the form's values and an undeclared one without a form (evidence: `CommandParameterDialogTest.*`, `CommandParameterDialogTest.EveryRowCarriesTheDescriptionAsTooltip`, `ACommandItemAsksForTheDeclaredParametersAndRunsThem`, `ACommandWithoutParametersRunsWithoutAForm`, `ASecondCollectionIsRefusedWhileOneIsOpen`, `CancellingPendingInputReleasesTheCollector`, `AButtonCannotStartACommandWhileAnotherWaitsForInput`) |
| T19 | Product input forms | a registered form replaces the generated one and its answer reaches the collector, the request's target reaches the form unchanged; a factory that declines falls back to the generated dialog; a form is asked for a command with an empty declaration; a duplicate row and an empty name/null factory are refused and unregistering restores the fallback (evidence: `CommandInputFormRegistryTest.ADuplicateIsRefusedAndUnregisterRestoresTheFallback`, `GuiTest.ARegisteredFormAnswersThroughTheCollectorAndSeesTheTarget`, `GuiTest.AFallingBackFactoryUsesTheGeneratedForm`, `GuiTest.AFormIsAskedForACommandWithoutADeclaration`; `robotstudio`'s `AddLinkForm` is the worked consumer) |
| T20 | an unknown name is a malformed call at every entry | `CommandArgumentsManagerTest.HelpLineAnswersTheUsageOrTheIndex` (`help no_such_command` is `InvalidArguments`), `CommandPolicyTest.AnExcludedCommandIsNotRegistered`, `CommandPolicyTest.AnExcludedNameCannotBecomeAnAlias`; an unknown option at the end of a line reports `unknown parameter --bogus` before any missing-value sentence (`CommandArgumentsTest.InvalidInvocationsNeverCreateACommand`) |
| T21 | a collection asked for on a non-application thread shows the same form - shown on the application thread - and the caller resumes with its answer; a command that pops a form started from a worker is posted there, closes the Backstage, asks through the same form and reaches the command with its values; the values entry is posted by the same rule, sends exactly what it states and opens no form; the console's item-by-item prompts are never the visual host's answer (evidence: `GuiTest.ACommandNeedingInteractionFromAWorkerShowsTheForm`, `GuiTest.AFormCommandStartedFromAWorkerAsksOnTheApplicationThread`, `GuiTest.AValuesCommandStartedFromAWorkerDispatchesOnTheApplicationThread`) |d `show_render_backends` answer their rows as a list of records and leave the rendering to the host, which prints them as a table in text mode and by the declaration in the JSON document (T17); `current_document` answers one record, rendered as its fields

| T23 | the medium states the width and the table fits it | a wide budget keeps short facts as columns and a narrow one moves the overflowing facts under the row, with the row's identity column always kept; a multi-line value forces its whole column to a note; no text line ends in spaces; the CLI asks its terminal (`ConsoleUserIO::terminalColumns()`: `TIOCGWINSZ` / `GetConsoleScreenBufferInfo`, then `COLUMNS`, then 80) and the console panel states its fixed-font viewport (evidence: `TextTableTest.*`, `CliResultTest.ResultTextMovesALongCellUnderItsOwnRow`, `CliListingTest.PluginTextStacksWhatDoesNotFitTheTerminal`) |
| T24 | `Source` parameter kind | a `Source` token and typed value parse as `scheme:address`; a bare path or empty scheme is refused by the converters; usage says `source`; the generated prompt calls `UserIO::askSourceAsync()` and the base implementation answers a `file:` source; `commandParameterKindName()` answers `source` (evidence: `CommandArgumentsManagerTest.ASourceParameterTakesOnlyCanonicalSourceText`, `CommandGrammarTest.TheExpectationPhraseIsTheWholeAdmittedSet`, `UserIOPromptTest.ASourceParameterPromptsThroughAskSourceAsync`, `CommandOutputSerializerTest` kind names) |

## 9. Status and Evolution

### 9.1 Current status

F1-F4 (tokenising, the carrier, history/events, the text entry), the declared model F7-F10, F12, generated help and completion F11, child arguments F13, the command-line length bound F14, declared outputs F15 and the GUI parameter form F16 are in the tree; the `Source` parameter kind (2.27) is in the tree (`appfw-document-model.md` F9); `test_createbox` is the first consumer of a declaration and its hand parser is gone, the demo parent `test_nested_progress` runs `test_nested_child` with a typed `steps` value and reads the child's declared `steps_completed`, the console host is the first HOST consumer: it prints every declared output with the result (`app-vntest-cli.md` F5, T27), and a GUI command item reaches the same values through the generated form (`meshstudio`'s ribbon, `.ai/design/meshstudio.md` F9); that form is now a modeless collector reached through `UserIO::readInputAsync()` (ADR-2026-12-01) (T1, T2, T3, T5, T6, T7, T8 closed). A product registers its own form when a command's input depends on the open document (`F17`: `CommandInputRequest`, `gui::CommandInputForm`, `gui::CommandInputFormRegistry`; `robotstudio`'s `add_link` is the worked consumer), and the collector prefers it over the generated dialog (T19 closed). `executeChild(name)` and `executeChild(name, args)` validate through the same funnel and never prompt. A declared output may carry a record or a list (`CommandShape`): `app_shell`'s `list_*` commands answer their rows as a list of records beside the text they paint, and the JSON document renders them by the declaration (T17).

### 9.2 Known gaps and backlog

- A text pipeline (T9) is backlog with its own trigger; the declared outputs of F15 and their listing/JSON rendering are in the tree. Object parameters (T4) are a separate item this page does not design.
- The result's human rendering is shared (2.25): `commandResultText()` draws the message and every declared output for both hosts, and the six `list_*` commands, `show_render_backends`, `current_document`, `show_help` and `toggle_console_log` answer without painting. What remains is the generic table's cost (6.18) - a flag column reads 1/0 and a bespoke line is gone - and a host that wants its own layout derives it from the declared data.
- The delegation of a command's whole input to the host-abstracted `UserIO::readInputAsync()` (2.11) is now complete on the visual side as well: the GUI item awaits it, and the generated form is modeless, owned by `VisualUserIO`, and cancelled through the same single interaction slot as console reads. A product-supplied editor (a per-command panel richer than the generated form) is now F17 and landed: the product registers a `gui::CommandInputForm`, the collector prefers it, and the panel still answers `CommandArguments` for the one validator. What is still absent is unifying the generated form onto the `InputBox` multi-field engine - a backlog item. A pick-in-view producer for `Point3d` was considered in ADR-2026-12-01 but has no trigger in the tree, so it is not a backlog item.
- The dispatcher-TRIGGERED prompting (a console line missing required parameters) has no automated test: that leg reads through the application's own `UserIO`, which the host creates, so a scripted host needs a seam that does not exist yet. The collector itself no longer shares that gap: `UserIOPromptTest` (test_appfw) drives `UserIO::readInputAsync()` through a scripted subclass - the base reaches only the single-item reads - so declaration order, the set spelling, the blank-optional rule and cancellation are pinned; only the wiring from `CommandManager` into the collector stays a console case (T10), and the prompt-answer half of F14's bound shares the same gap.
The console shell's half of 2.25 is the same shape: after one-shot `exec` was removed, `test_cli` starts the shell only
when stdin is a terminal, so a REPL line's declared table is compile-checked but never exercised (the panel's half is
pinned by `test_gui`, and `commandOutputsForLine()` itself by `test_appfw`).

### 9.3 Compatibility and migration

Adding `extensions` and `require_existing` to `CommandParameter` widens the declaration table every plugin compiles, and appending `readInputAsync()` to the `UserIO` vtable adds a slot, so the plugin ABI is **19u**: a plugin built against 18u must be rebuilt before it loads.

Adding the `parameterSets()` virtual and changing the `CommandArguments` / `CommandInfo` layouts was plugin-ABI revision **16u**; caching the declaration in the console's `ConsoleCommandEntry` (F11) is **17u**; appending `executeChild(name, args)` to the `CommandExecutionContext` vtable (F13) and `outputs()` to `Command`'s, plus the output table in `CommandResult` (F15), is **18u**, so every plugin is rebuilt (the revision history is in `appfw-plugin-system.md` §9.3). A command without a declaration is unaffected: it keeps `tokens()` and the empty parameter set, and it declares no outputs, so its result carries none. `CommandStatus` gained `InvalidArguments`, so a switch over the status should handle it. History text changes only for declared commands; `test_createbox` migrated from hand parsing to its two declared sets, so its record is now canonical `--name value` text, a malformed line is `InvalidArguments` (CLI exit 2) and a bare console call asks for the default `size` set's values instead of asking the mode first (`corners` still selects the second set). A command line longer than 8192 characters - the typed line, or the summed argument text of a programmatic carrier - is now `InvalidArguments` for every command (F14): a scripted call that used to carry an over-long line gets the usage exit code instead. No layout changed for F14, so it rides the same 18u revision.

The `Source` parameter kind (2.27) adds an enumerator to `CommandParameterKind`, which every plugin's parameter table carries; it landed with the source-facts refactor as plugin ABI 46u (`appfw-document-model.md` 9.3), so every plugin is rebuilt.

The declaration's operations (`selectParameterSet`, `CommandArgumentReading`, `checkArguments`, `commandUsageText`) left the SDK headers for the private `CommandGrammar.hpp` (2.19): no layout and no exported name changed, so a plugin binary loads unchanged, and a plugin that called one of them - none in the tree - would no longer compile. The public half was split by domain in the same batch - `CommandDeclaration.hpp` (2.19), `CommandAvailability.hpp` (2.20) and `Command.hpp` for the operation - which moves declarations between headers and changes no layout, so the plugin ABI revision stays **19u**.

Product input forms (`F17`) append `readInputAsync(const CommandInputRequest&)` to the `UserIO` vtable and rebase `CommandParameterDialog` onto `gui::CommandInputForm`, which changes that class' vtable and layout: the plugin ABI is **29u**, so every plugin is rebuilt before it loads. The request overload is appended after every earlier virtual (`hasPendingInput()` included), so the slots an older host already used keep their indices and its three-parameter override still answers. `CommandInputRequest`, `gui::CommandInputForm` and `gui::CommandInputFormRegistry` are new SDK types; `GuiApplication::commandInputFormRegistry()` and `CommandManager::canonicalName()` are non-virtual additions, so nothing a plugin compiles changes layout.

A parameter's caption and its object-name flag (`2.23`) widen `CommandParameter`, which every plugin returns by value in its declared tables, and `CommandParameterDialog` gained a protected virtual `objectNames()`: the plugin ABI is **30u**, so every plugin is rebuilt before it loads. A command that does not state the two fields is unaffected - its tokens, its statuses and its record are the same - and the fragment only chooses how a row is DRAWN, so nothing a script typed changes meaning.

The generated help, the cached output declaration and the machine-readable result add `commandHelpText()`, `CommandManager::commandOutputs()` and `CommandInfo::outputs`: `CommandInfo` is a value the manager returns (not a structure a plugin fills) and the other two are manager/mechanism additions, so no plugin-facing vtable, declaration table or carrier changed and the plugin ABI revision stays **32u**. The CLI's `--json` document (`app-vntest-cli.md` F5) is appfw's private CLI code reading that cache; it adds no SDK surface.

An output declaration now states a `CommandShape` - `CommandOutput::kind` became `CommandOutput::shape`, a scalar output stating `CommandShape::leaf(kind)` - and `CommandValue` gained one sequence alternative, so the plugin ABI is **33u** and every plugin is rebuilt. `CommandValue::Kind` gained `List`, and `toString()` answers empty for a sequence because no declared parameter converts to one and no canonical record carries one; a parameter carrier is unchanged. `PluginState` gained one stable spelling (`pluginStateName()`), so the CLI's plugin document and a command's rows cannot name one state two ways.

The shared result renderer (`2.25`) adds a private header (`src/fw/appfw/src/CommandResultText.hpp`), exported for the module's own tests like `CliResult.hpp`, and `CommandManager::commandOutputsForLine()` is a non-virtual addition: no plugin-facing vtable, declaration table or carrier changed, so the plugin ABI stays **33u**. A command that stops painting its answer changes nothing a plugin compiles - it declares the same outputs it already did.

The document writer is named for what it does (`G1`/`G6`: "format" already names the document kind a person selects with `--format`). `ICommandOutputFormatter` is renamed `ICommandOutputSerializer` with `format()` -> `serialize()`, `CommandOutputFormatterInfo` is renamed `CommandOutputSerializerInfo`, and the manager's four members are `registerCommandOutputSerializer()`, `unregisterCommandOutputSerializer()`, `commandOutputSerializer()` and `commandOutputSerializers()`, with `PluginLoadContext::registerCommandOutputSerializer()` beside them. The format's name (`json`) and its document are unchanged. A renamed plugin-facing SDK type changes the symbols a plugin links against, so the plugin ABI is **34u** and every plugin is rebuilt before it loads; no alias keeps the old spelling, because one concept keeps one name.

The width-aware layout (`2.25`) adds the private header pair `src/fw/appfw/src/TextTable.hpp/.cpp` (exported for the module's own tests), changes the signatures of the private `commandResultText()` / `cliResultText()` / `cliPrintResult()` / `cliPluginListText()`, and adds the non-virtual `ConsolePanel::columns()` plus the private `ConsoleUserIO::terminalColumns()`: none of them is a plugin-facing vtable, declaration table or carrier, so the plugin ABI stays **34u**. A product that never reads a width is unaffected - every text answer keeps its words, and only the line breaks follow the medium.

## 10. References

### 10.1 Code
- `src/fw/appfw/sdk/vine/appfw/CommandInputRequest.hpp` (the collection request and its two includes)
- `src/fw/appfw/sdk/vine/appfw/gui/CommandInputForm.hpp`, `src/fw/appfw/src/gui/CommandInputForm.cpp` (the form base)
- `src/fw/appfw/sdk/vine/appfw/gui/CommandInputFormRegistry.hpp`, `src/fw/appfw/src/gui/CommandInputFormRegistry.cpp` (the host table)

- `src/fw/appfw/sdk/vine/appfw/CommandArguments.hpp`, `src/fw/appfw/src/CommandArguments.cpp`
- `src/fw/appfw/sdk/vine/appfw/Command.hpp`, `src/fw/appfw/sdk/vine/appfw/CommandDeclaration.hpp`, `src/fw/appfw/sd
- `src/apps/robotstudio/plugins/robotstudio/src/forms/ProductInputForm.hpp`, `src/apps/robotstudio/plugins/robotstudio/src/forms/ProductInputForm.cpp` (the worked product form: the generated dialog plus the open document's names), `src/fw/appfw/sdk/vine/appfw/CommandAvailability.hpp`, `src/fw/appfw/src/CommandAvailability.cpp`, `src/fw/appfw/src/CommandGrammar.hpp`, `src/fw/appfw/src/CommandGrammar.cpp`, `src/fw/appfw/sdk/vine/appfw/CommandManager.hpp`, `src/fw/appfw/src/CommandManager.cpp`
- `src/fw/appfw/src/cli/CliApplication.cpp` (exit-code mapping), `src/fw/appfw/src/cli/CliListingText.cpp` (the listing's usage row), `src/fw/appfw/src/gui/VisualUserIO.cpp` (console dispatch)
- `src/fw/appfw/src/CommandResultText.hpp`, `src/fw/appfw/src/CommandResultText.cpp` (the ONE human renderer both hosts call)
- `src/fw/appfw/sdk/vine/appfw/gui/ConsolePanel.hpp`, `src/fw/appfw/src/gui/CommandCompleter.hpp`, `src/fw/appfw/src/gui/CommandCompleter.cpp` (the popup and its declaration-driven word completion)
- `src/apps/vntest/plugins/test_plugin/src/commands/TestCreateBoxCommand.cpp` (the first consumer of a declaration)
- `tests/test_appfw/CommandArgumentsTest.cpp`, `tests/test_cli/CliApplicationTest.cpp`

### 10.2 Documents and ADRs

- `appfw-command-manager.md` (chains, history, events), `appfw-userio.md` (the read calls the prompts use)
- `app-vntest-cli.md` (exit codes and REPL command dispatch), `appfw-app-hosts.md` (declared availability, the listing)
- `.ai/backlog/appfw-command-arguments.md` (the open items), `.ai/bugs/` for the command-manager lifetime findings

### 10.3 External sources

- Blender `bpy.types.Operator` and its RNA properties: https://docs.blender.org/api/current/bpy.types.Operator.html - one declaration drives validation, the redo panel and the Python call; `poll()` returns "can this run" and never runs it (2.20), `execute()` runs it.
- COM `IOleCommandTarget::QueryStatus` beside `Exec`: https://learn.microsoft.com/en-us/windows/win32/api/docobj/nf-docobj-iolecommandtarget-querystatus - a target is asked for its commands' status before the UI offers them, and the status query cannot execute anything (2.20).
- VS Code when-clause contexts: https://code.visualstudio.com/api/references/when-clause-contexts - enablement is stated on the menu or keybinding contribution, outside the command implementation, which is the same separation seen from the host side (2.20).
- Eclipse Commands parameters and `ParameterizedCommand`: https://help.eclipse.org/latest/topic/org.eclipse.platform.doc.isv/reference/api/org/eclipse/core/commands/ParameterizedCommand.html - a declared parameter and a serialisable invocation.
- PowerShell advanced functions (`Parameter`, `ParameterSetName`, `ValidateSet`): https://learn.microsoft.com/powershell/scripting/developer/cmdlet/parameter-attribute-declaration
- clap derive API: https://docs.rs/clap/latest/clap/ - usage, completion and conflicts generated from the declaration.
- click options and `prompt=True`: https://click.palletsprojects.com/en/stable/options/
- Emacs `interactive` call specs: https://www.gnu.org/software/emacs/manual/html_node/elisp/Interactive-Call.html - one spec serves prompting and programmatic calls.
- VS Code commands API: https://code.visualstudio.com/api/references/commands - untyped arguments, the counter-example for a command with a text entry.
- Qt `QCommandLineParser`: https://doc.qt.io/qt-6/qcommandlineparser.html
- Maya command flags and Rhino `GetOption` prompts: the prompt-driven alternative a macro cannot replay.
