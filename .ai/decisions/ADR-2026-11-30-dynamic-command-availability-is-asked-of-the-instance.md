# ADR-2026-11-30: dynamic command availability is asked of the instance

- Status: accepted
- Date: 2026-11-30
- Related: `../design/appfw-app-hosts.md` §2.7 / §6.12, `../design/appfw-command-binding.md` F2 / F6, `../design/appfw-command-manager.md` F8, `ADR-2026-11-29-command-availability-is-declared.md`

## Background

`CommandRequirements` answers the facts the framework can type: a target, a document type, a host capability, an
interactive terminal. A command that refuses for a reason the declarations cannot carry -- nothing is selected, the
editor is in the wrong mode, the device is busy -- says so from `Command::availability()`, and the dispatch path turns
that answer into `NotApplicable` before the body runs.

The command UI could not ask the same question. `CommandBinding` evaluated the cached declared requirements only, so
such an item stayed clickable until the click proved it wrong, and `CommandManager::commandAvailability()` carried the
same limitation: the name answered a different question than the dispatch did.

The trigger recorded by the earlier ADR was "a command needs a condition that cannot be typed as
target/document-type/view-kind/host-capability/interactive". That is the ordinary case for any editor-like command,
and an SDK that ships the declared half only leaves every consumer to re-derive the other half, each with its own
drift.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep `NotApplicable` at dispatch only | No construction per refresh; nothing to notify | The item is clickable until it is refused; the UI cannot explain itself; every host re-learns the same limitation |
| B. Ask the command itself on every refresh (chosen) | The UI shows the dispatch's answer; one implementation (`Command::availability()`) answers both doors | One command construction per refresh per bound item; a producer must announce when the fact moves |
| C. Add more declared fields for every dynamic condition | No instance needed | The vocabulary grows per consumer, and selection count / edit mode / device state are not framework-owned facts; a field nobody maintains becomes a second truth |
| D. Poll the answer on a timer | No producer has to announce anything | Cost follows the clock for every bound item and the answer is still a tick old (`G10`) |
| E. Let each item carry its own availability provider, like the checked provider | No manager change | A second implementation of the command's own judgement; the condition is written twice and the copies drift (`G1`, `G7`) |

## Decision

Adopt B, in two halves that belong to the same fact.

**The query** is `CommandManager::commandAvailability(name, context)`. It resolves the name once, refuses unknown and
user-disabled names without touching a factory, and otherwise builds one instance, asks `availability()` and destroys
it. A factory that produces nothing, or an `availability()` that throws, is reported as
`CommandAvailabilityReason::Unavailable` with the diagnostic in `detail` and a log line: a refresh runs inside an
event handler, so a broken command loses its item rather than terminating the process.

**The declared half keeps a name of its own**: `declaredCommandAvailability()`. A listing walks every registered
command, and a query that builds each one would run N factories for a listing; the CLI keeps using the cheap answer and
says so. Making the plain name the complete answer is deliberate: "the command's availability" is what
`Command::availability()` is, and a caller who has not read about halves should get the truthful answer.

**The announcement** is `CommandManager::availabilityChanged` plus `notifyAvailabilityChanged()`. The manager holds no
knowledge of what the fact is; the owner (a document's selection, an edit mode) says it moved, and every bound item
re-asks. It is a separate signal from `commandsChanged`: the registered set did not change, so a listing-only listener
has nothing to re-read.

`CommandBinding` drops its `isCommandEnabled()` pre-check (the query answers that itself), asks the full answer, and
follows `availabilityChanged`. A refusal's `detail` is written under the command description in the tooltip, so a
greyed item explains itself.

## Consequences

- Good: an item greys out exactly when the dispatch would refuse, with the same reason and detail; the tooltip says
  why; the CLI listing keeps its "never build a command" cost.
- Good: one notification is enough for every bound item, and a document that never announces degrades to the previous
  behaviour (a refusal at the click) instead of an error.
- Bad / cost: one command construction per refresh per bound item; a producer that announces per frame prices every
  item per frame, which is why the notification is documented as one per change rather than one per item.
- Bad / cost: `CommandManager` gains one `Event` member (a layout change of a class plugins only reference by a
  pointer). `Command`'s vtable, `CommandRequirements`, `CommandContext` and `CommandTarget` are unchanged, so the
  plugin ABI stays 14u.
- Bad / cost: `CommandAvailabilityReason` gains `NotApplicable` (a dynamic refusal) and `Unavailable` (the command
  could not be asked); the CLI's reason spelling gains one entry each, and every consumer that switches over the enum
  exhaustively must handle them.
- Trigger (when to reopen): a producer needs to notify per frame and the construction shows up in a profile, or a
  listing must grey out an ability without an instance -- that is the declared-capability-set backlog item (`T12`),
  not another query.

## Evidence

- `CommandBinding::refresh()` used to call `isCommandEnabled()` and then `commandAvailability()`, both of which
  answered the declared half; `ShadingModeCommands.cpp` and `model_viewer`'s commands carry the dynamic half in the
  body, which is what an item could not see.
- `tests/test_gui/test_gui.cpp`: `CommandAvailabilityAsksTheCommandItself` (one instance per query, destroyed; declared
  and dynamic halves answer differently), `CommandAvailabilityTurnsAThrowingAnswerIntoUnavailable`,
  `RibbonItemFollowsTheDynamicAvailability` (grey at bind time, stale until notified, correct after one notification,
  tooltip carries the detail), `CurrentDocumentChangeReasksTheDynamicAvailability` (a document switch already re-asks
  through `DocumentManager::currentChanged`, so no notification is needed for it).
- `tests/test_cli` keeps `ListCommandsReportsRequirementsAndAvailability` on the declared answer; the reason spelling
  test covers the two new values.
