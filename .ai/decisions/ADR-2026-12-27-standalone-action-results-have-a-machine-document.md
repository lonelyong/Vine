# ADR-2026-12-27: standalone action results have a machine document

- Status: accepted
- Date: 2026-12-27
- Related: `../design/appfw-cli.md` §2.4 / §2.5, `../decisions/ADR-2026-12-27-cli-actions-are-declared-framework-jobs.md`,
  `tests/test_cli`

## Background

Standalone product actions already return a structured `CommandResult` with declared `CommandOutput` values, and the
setup refuses undeclared or wrongly shaped outputs before rendering. A script still had no way to read that answer:
the runner wrote human text only, while the host `exec` action could select the JSON document through its own
`--format` / `--json` options.

A process-level machine-result option could not reuse either spelling: `--format` is already a product action's own
option (`convert --format obj`), and `--json` already names per-action documents on the built-in actions
(`version --json`, query `--json`). Pre-host product actions also have no `Application` or plugin-loaded serializer
registry, while the built-in JSON document vocabulary already exists and is independent of a host.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Give the process level `--format <name>` for machine results | Familiar word | Collides with `convert --format`; one token would mean an input format and an output document depending on position (`G1`, `G4`) |
| B. Give the process level `--json` | Short | Collides with action-owned `--json` on `version` and queries; a second spelling for the same document with a different level rule (`G1`, `G6`) |
| C. Add a process-level `--result-format <name>` scoped to standalone product actions, backed by the built-in result document vocabulary (chosen) | Explicit noun and no collision; works before the host with no plugin load; reuses declared outputs, output validation and the shared JSON document/schema; one framework path for every product action (`G1`, `G4`, `G7`) | One more process option; `CliInvocation` gains a field; only built-in formats are available pre-host |
| D. Let each action declare or write its own JSON document | No framework vocabulary | Duplicates the schema and ordering in every product; drifts from the text renderer and breaks declared-output contract (`G1`, `G6`, `G12`) |

## Decision

- A new process option `--result-format <name>` has scope `ProductAction`: it is accepted before a declared standalone
  product action, refused with a host action (`'--result-format' applies only to a standalone product action`) and
  refused with a pre-boot answer under the existing pre-boot rule. It is non-repeatable and takes either
  `--result-format <name>` or `--result-format=<name>`.
- The parser validates the value against the built-in result format table in private `CliResult.*`; `json` is the first
  entry, named by `JsonCommandOutputSerializer::kFormatName` so the serializer and the option table cannot disagree.
  `CliInvocation::result_format` carries the selection; empty keeps the human rendering.
- `CliResult.*` keeps a closed built-in format table (name + serializer factory); `cliSerializeResult()` renders a
  declared action result through the same `JsonCommandOutputSerializer` document (`kCommandDocumentSchema`, `status`,
  `message`, declared `outputs` in declaration order) used by the framework result vocabulary; `CommandResult::data()` remains
  opaque and is never serialized.
- With a result format selected, the runner writes one document to stdout for every status, starts no progress reporter
  (the same rule as the host's document mode), and the process exit code carries the outcome. `parseCliInvocation()`
  preserves the partial `CliInvocation` on every refusal, so any parse-time refusal after the option was parsed answers
  one JSON document on stdout; a prepare-hook or process failure while a standalone action is running with the option
  also answers one Failed document. The runner routes action results, parse refusals and action failures through one
  emission choice.
- Host actions keep their own document choices (query/version `--json`); the new option is not a second
  process-level spelling for them.

## Consequences

- Good: every declared product action (BrepStudio and MeshStudio `convert` today) gains a script contract with no
  product code; tests consume the document end to end; the schema, value rendering and declaration-order rule stay
  shared with command results.
- Bad / cost: a pre-host action cannot select a plugin-registered serializer because it loads no plugin; the built-in
  `json` format is the only entry until a pre-host serializer table has a consumer. Adding `CliInvocation::result_format`
  is an appfw SDK change for in-tree front ends; no CLI type crosses the plugin boundary.
- Trigger (when to reopen): a second pre-host format or a product needs its own result document; add it to the built-in
  result format table (`CliResult.*`) rather than loading plugins or letting an action write its own document.

## Evidence

- `src/fw/appfw/sdk/vine/appfw/cli/CliOptions.hpp`: `CliInvocation::result_format`.
- `src/fw/appfw/src/cli/CliOptions.cpp`, `CliActionTable.hpp`, `CliFrontEnd.cpp`: option scope/validation, help,
  document rendering and parse-time refusal document.
- `src/fw/appfw/src/cli/CliResult.hpp/.cpp`, `JsonCommandOutputSerializer.hpp/.cpp`: built-in format table and shared
  serializer.
- `tests/test_cli/CliOptionsTest.cpp`, `CliFrontEndTest.cpp`, `CliActionTest.cpp`; CTest `meshstudio_cli_convert`,
  `brepstudio_cli_convert` assert the machine document and refusal paths.

## Correction (appended 2026-12-27)

The host's one-shot `exec` action was removed, so host actions have no command-result format choice; a query/version
action keeps only its own `--json` (`ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`). The shared JSON result
serializer still backs both the product-action machine document and the framework's result vocabulary. MeshStudio now
has three product actions (`convert`, `simplify`, `generate-normals`); each gains the same document contract.

## Correction (appended 2026-12-27): option placement

`--result-format <name>` is a process option, so it follows `ADR-2026-12-27-process-options-are-position-independent.md`:
it is accepted before or after a declared standalone product action until `--`, with the same `ProductAction` scope
and refusals. The before-action placement in the decision above records the grammar at the time of that decision.
