# ADR-2026-12-14: a command declaration has one spelling

- Status: accepted
- Date: 2026-12-14
- Related: `../design/appfw-app-hosts.md` §2.7 / F2 / R17-R18 / N9, `../design/appfw-command-manager.md` F8 / R8,
  `../design/appfw-command-arguments.md` §4, `../design/appfw-close-and-quit.md` §9.3

## Background

Two types declared what a command needs. `CommandFlags` carried the execution traits `Undoable`, `Exclusive` and
`LongRunning`, but also `NeedsDocument` and `NeedsView`. `CommandRequirements` then grew `needs_document`,
`needs_view`, `document_types`, host capabilities and interactive input - the same two target facts under a second
spelling - plus `top_level_only`, whose own documentation said it is "an admission rule, not an availability one".

`Command::effectiveRequirements()` merged the legacy flag bits into the requirements value, and the manager, the
listing cache and the default `availability()` read that merged value. The merge was a deliberate compatibility
layer, but it made the declaration one fact in two places: a command could answer `NeedsDocument` in `flags()` and
`needs_document = false` in `requirements()`, and every reader had to know which spelling won. A command declined to
use `NeedsView` in its requirements still worked, so the two spellings never converged. `top_level_only` then made a
third kind: a scheduling/admission fact living in the availability value, which a listing had to ignore.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep the merge (status quo) | No plugin rebuild; old commands keep working | Two spellings of one fact and a merge whose input two callers can disagree on; a listing must know which fields are not availability; every new target fact gets a flag candidate (`G1`, `G4`) |
| B. Move target presence into `CommandFlags` | One type for everything a command declares | Flags become a bag of context facts; `document_types` and host capabilities cannot be flags, so the split returns immediately; the listing loses typed fields |
| C. Make `CommandRequirements` the one declaration, flags scheduling only (chosen) | Each type has one subject: flags say how a run is SCHEDULED, requirements say what its context must PROVIDE; `top_level_only` returns to the scheduling side; the listing reads one target field | Plugin ABI break: the flag values and the requirements layout change; 26 in-tree uses migrate |
| D. Deprecate the flags but keep honoring them | Old source builds still load | An old plugin that sets only the retired bit would have its guard silently ignored, which is worse than refusing it; the repo keeps no alias, and a shim is the merge under another name |
| E. Rename `CommandRequirements` to `CommandAdmission` and leave the flags | `top_level_only` fits the name | Target presence would still be declared twice, and a plugin author would have to learn which facts are admission and which are flags (`G4`) |

## Decision

Adopt C.

- `CommandFlags` is the **scheduling** vocabulary: `Undoable`, `Exclusive`, `LongRunning`, `TopLevelOnly` (`1 << 5`).
  The retired `1 << 3` / `1 << 4` bits stay unused; values are never renumbered.
- `CommandRequirements` is the **context** vocabulary: `needs_document`, `needs_view`, `document_types`,
  `host_capabilities`, `interactive`. A non-empty `document_types` still implies `needs_document` inside `evaluate()`;
  that is one field read twice, not two declarations.
- `Command::effectiveRequirements()` is deleted. The manager, the registration cache and the default
  `availability()` read `requirements()` directly; the top-level admission check reads
  `testFlag(flags(), CommandFlags::TopLevelOnly)`.
- `close_document` - the command that motivated `top_level_only` - declares `CommandFlags::TopLevelOnly` and
  `needs_document`.
- Plugin ABI is **35u**: the flag values and `CommandRequirements`' layout cross the plugin boundary, so every plugin
  is rebuilt. An old plugin that still sets the retired bits is refused by the handshake instead of running with a
  guard the host no longer reads.

## Consequences

- Good: one fact has one spelling; the listing's `requirements` and its `flags` cannot disagree; a scheduling trait no
  longer claims to be an availability answer.
- Good: the CLI/JSON declaration now prints `top-level-only` among the execution flags, where it belongs.
- Cost: every plugin rebuilds at 35u, and an out-of-tree command that used `CommandFlags::NeedsDocument` /
  `NeedsView` must move the fact to `requirements()`. There is no compatibility path, by design (`G4`: a silent
  fallback would hide the migration).
- Cost: `CommandRequirements` is smaller, so its layout differs; a plugin that returns it by value must be rebuilt,
  which the handshake enforces before the value is read.
