# Review 35 — the cost column joined by an address: a replaced pass inherited the removed pass' number

Dated: 2026-11-28. Non-authoritative: this page records the review that produced the
current design; the normative text is `.ai/design/graphics-architecture.md` 2.20,
`.ai/design/graphics-threading.md` 2.12 and `detail::PassCost` (`EngineFrame.hpp`).

Scope: the ONE cross-frame join in the graphics module - `FrameTable::PassRow::record_micros`, where the last
answered frame's per-pass cost is attached to the rows a host reads NOW. Review 34 named the two open
declaration items (`T80`, `T81`) but found no measured symptom; this round looked for one in the cold path
the census (review 22) did not classify: a diagnostic table that joins an older answer to current rows.

## 1. The defect

`detail::PassCost` carried `const void* pass` - the pass NODE's address - and
`SessionShape::frameTable` joined `cost.pass == slot.pass.get()`. The comment claimed the token was identity
("a pass that arrived after the measured frame never inherits a neighbour's cost"), but an address is only a
stand-in: a whole-session plan REMOVES a row in phase 1 before phase 2 allocates the replacement node
(`applyPlanRows`), so the allocator very often hands the removed node's block to its successor - the same
reuse review 22 `Z32` measured for a replaced light, and the reason `SessionShape::Slot::registration`
exists for deferred take-backs.

**Measured (2026-11-28).** A pass with a 2000-node scene runs one frame (`record_micros` 2251 us). A
whole-session plan replaces it with a same-kind pass under a new name: the new node receives the old node's
address, and the new row reports the old pass' **2251 us** although it has never run. Silent: every counter
reads healthy, and the number is the one a host reads to decide which pass to look at.

This is `graphics-architecture.md` 2.20's class exactly - a derived value naming its input by a stand-in -
and the shape (`Slot::registration`) already existed one file away, used by the take-back path for the same
reason ("the address alone no longer can", `deferTakeBack`'s comment).

## 2. Witness

`RenderEngineTest.ARecycledPassAddressDoesNotInheritTheRemovedPassesCost`:

1. run one frame with a measurable pass and capture its node address;
2. apply a whole-session plan that states only a different-named same-kind pass;
3. assert the replacement node HAS the removed node's address (the dangerous configuration - the same
   precondition `Z32` uses), then assert its `record_micros` is 0.

Red-first: failed on the unfixed code with **2251** against 0 at the cost assertion, the address precondition
passing. Green after the fix (25 ms). Mutation on the fixed join (`cost.registration == slot.registration`
-> `cost.registration != 0U`, "any answered row is taken") reddens BOTH cost cases - the neighbouring
`TheFrameTableCarriesWhatEachPassLastCost` at its "did not run" row (2525) and this one (2262); restored by
rewriting the file, both green again, `grep MUTATION` 0.

## 3. Fix

- `detail::PassCost` carries `std::uint64_t registration` (the row's ticket, `Slot::registration`, monotonic
  and never handed out twice) instead of the pass pointer; the class note states the measured reuse.
- `EngineCompile` fills it from the slot it already walks; `SessionShape::frameTable` joins on it.
- Docs: `graphics-threading.md` 2.12 ("BY PASS IDENTITY" was the false claim), `graphics-architecture.md`
  2.20 gains the fifth spelling ("a row across frames"), `SessionShape.hpp` / `FrameTable.hpp` state the
  ticket join and the zero-for-a-replacement rule.

No public signature changed: `PassCost` is `detail::`, and `FrameTable`'s host-visible fields are unchanged.

## 4. Examined, no further finding

- `FrameTable::PassRow::pass` is a BORROWED display pointer in a snapshot; a host comparing it after the pass
  was removed is comparing snapshots, not asking the engine to join.
- `Slot::owner` is compared only against a live owner by the caller's contract; `DeferredTakeBack` already
  uses the ticket.
- `RenderEngine::presentedCamera` / `frameResult` carry VALUES in the frame (`View`, `SceneSnapshotRef`), not
  addresses; nothing else joins across frames.

## 5. Gates

`test_graphics` (full suite) green, `test_vk` / `test_core` untouched by the change but rebuilt with the
header; doc gates 0/0/0/0 after the `.ai` edits; `grep -rn MUTATION src/ tests/` 0. Numbers in the session
log (`.ai/memory/graphics.md`).
