# ADR-2026-12-10: liveness is a lease the value states, not a share the cache holds

- Status: accepted
- Date: 2026-12-10
- Supersedes: `ADR-2026-11-09-address-keys-hold-the-object.md` (its rule "holding is identity, so hold it as long as the
  key stays queryable"). It also replaces the HOLDING half of
  `ADR-2026-11-27-a-held-entry-is-withdrawn-at-the-frames-end.md`; that ADR's other half - an entry is withdrawn at a
  frame end, never at the instant a host lets go - stands and is now the sweep's rule.
- Related: `../design/vk-backend.md` 2.5 / 2.25, `../design/graphics-content-lifecycle.md` 2.4 / 2.5 / 2.9 / 2.10,
  `../design/graphics-threading.md` (the no-callback rule), `../design/graphics-architecture.md` 2.21 (the four
  identity shapes), `src/base/core/sdk/vine/Lease.hpp`,
  `../research/graphics-2026-12-10-residency-lifetime-proposal.md` (§2.2, §7 `D8` / `D15` / `D16`, §9.3)

## Background

Every residency cache in `gfx_backend_vk` is keyed by a host value's address and outlives a frame: a geometry entry by
its `GeometryDescription`, a program entry by its `ShaderProgramDescription`, a texture entry by its `Texture`, an upload
by a `Buffer`'s `(address, revision)`. Each of them held one `intrusive_ptr` of the value its key names, and that single
member did two unrelated jobs:

1. **validity** - it kept the immutable value (the description, the texture, the bytes' `Buffer`) so the entry's own
   bindings stayed describable;
2. **liveness** - because that hold was the only thing the value's refcount could see, "nobody outside the caches names
   this any more" was inferred from the SAME counter.

Job 2 cannot be done by a counter. A counter can only be read, and it necessarily contains the cache's own shares, so
every attempt to recover the outside count ends up subtracting shares the cache does not own:

- `F1` - two devices each hold their own entry, so each reads the other's share as "somebody else still wants this" and
  neither ever reclaims.
- `F3` - a release could only name the current revision, so it built the value (an allocation on a host's release path)
  just to look itself up.
- `F6` - finding who still holds a value meant walking the whole table.
- `F2` - and the walk missed one kind of reader, because "who holds this" and "who reads these bytes" are two questions.

The tree already owns the capability this needs: `vn::Lease<T>` with `detail::LeaseCell<T>` (`Lease.hpp`) - an owner-side
statement of its own end, a holder-side read, one shared cell for any number of holders. `RenderEngine` mints one today
and six types hold it (`OutputRegistry`, `PassRegistry`, `SceneView`, `DiagnosticsHandle`, the frame-area handles). What
the cell lacked was a thread contract: its target was a plain pointer, so a holder on another thread could not safely ask.
That half shipped first (the cell's target is now `std::atomic<T*>`, a release store against an acquire load), and the
residency tables are its second consumer.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep the share, and subtract the cache's own shares at the sweep | Local, no new concept | A walk reading a counter cannot see another device's entry (`F1`), so it needs a per-device address→count and the ordering invariant "count down before the share" - the shape `D12`/`D2` reject. Subtracting is arithmetic over entries the cache does not own (`G1`, `G11`) |
| B. A verb on `RefCounted` plus one control-block pointer on every root-tied type (`D8`) | Works, and the announcement becomes automatic | Puts a pointer on all 26 root types to serve four; adds a **second counted object** beside `intrusive_ptr` (its own count, header, ADL friends) - two implementations of one idea (`G1`); grows the root's API for a capability the framework already ships as `Lease` (`G14`, `G8`, `G6`) |
| C. An observer list on the owner: `mutex` + `vector<shared_ptr<Token>>`, or an intrusive lock-free stack (`D15`) | The shape this question is usually answered with | The death becomes `O(N)` inside a destructor and takes a mutex there; a holder that ends for a reason OTHER than the value's death (a new revision, an eviction, a device reset) must unregister or leak its node until the value dies; a lock-free stack has no back edge, so a middle node cannot be removed at all (`G10`, `G11`, `G7`) |
| D. An owner-side mixin or base (`LeaseSource<Derived>`) that announces automatically (`D16`) | Removes the three lines a watched type writes | A base destructor runs AFTER the derived members, so the announcement is late (a holder would still see "alive" over a half-destroyed value); a member works only if it is declared last, which is a declaration-order convention a later field silently breaks with no compile error (`G11`, `G1`) |
| E. A weak handle in `base/core`, `shared_ptr`-owned values, or an id registry (`D3`/`D4`/`D5`) | Each is mechanically possible; `shared_ptr` + `weak_ptr` is already used for entries and the park | `RefCounted`'s counter lives IN the object, so a weak handle needs a control block beside it - a redesign of the primitive every holder uses, paid by every reference-counted object to serve four (`G14`, `G10`); an id neither ends an entry nor answers two caches (`D3`), `Geometry` has none, and the identity registry's `alive()` takes a process-global lock documented "never per frame" while a sweep runs per entry per frame |

Chosen: **the framework's `Lease`** - the value states its own end into the one cell every holder reads, and an entry
holds a lease instead of a share.

## Decision

- **Four values are watched**, because those are the four a table is keyed by: `Buffer<T>`, `GeometryDescription`,
  `ShaderProgramDescription`, `Texture`. Each keeps one `std::shared_ptr<detail::LeaseCell<T>>`, calls `announceAlive(this)`
  in its constructor, `announceDead()` as the FIRST statement of its destructor body, and mints `Lease<T>` from `lease()`.
  Nothing else in `base/core` or `graphics` gains a member.
- **A cache entry holds a `Lease`, never a share**, plus the scalars it needs beside it (`StreamEntry::revision`,
  `ProgramEntry::program`, the texture entry's `revision`). An entry that ends for a reason of its own (a new revision, an
  eviction, a release) simply drops its handle - dropping the handle IS the unsubscription, which is why nothing has to
  be unregistered.
- **The question is asked where it is cheap**: a frame's end asks each entry's lease (`sweepUnheldGeometries`, then
  `sweepUnheldStreams`, `sweepUnheldPrograms`, `ContentImages::sweepUnheldTextures`), and every lookup validates the lease
  before serving a row. `releaseContent` runs the same withdrawal body a sweep uses, so "when does this entry end" has one
  answer.
- **The death path CALLS NOTHING**: `announceDead()` is one release store and reads no member, takes no lock, allocates
  nothing, calls nothing. No callback, no observer, no queue, no retirement at the instant of death - the announcing
  thread's stack stays the only thing that runs. (`graphics-threading.md` states this as the no-callback rule; it is the
  rule that keeps a destructor from re-entering the cache lock a frame head holds.)
- **Thread contract**: the owner announces on its own thread; a holder may ask from any thread; a non-null `get()` means
  "alive at the load", never "alive while I use it". The intended cross-thread use is the evicting direction - a frame
  end that asks once and acts on the empty answer.

## Consequences

- Good: `F1`, `F2`, `F3` and `F6` are closed by construction rather than by arithmetic. Each device holds its own lease,
  so no device can look like an outside holder to another and both end their own entry at their own next frame end
  (`VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue`); a release names the value the object has cached and
  builds nothing; dropping the host's last reference is the only announcement such a host can make, and it is enough.
- Good: what a value pays is one member and one cell. Measured on this machine: 7-8 ns per cell (`make_shared` +
  announce + read), ~3 % of a mesh-sized (48 KB) `Buffer`'s construction. The 22 types that are never leased do not
  change layout at all, and a class of 26 root types stays free of the mechanism.
- Cost: the announcement is a line a new watched type can forget, and forgetting it leaves a cell naming storage the
  destructor is releasing. That is pinned twice - the body-placement rule in `Lease`'s own note and one case per watched
  type - and it is the reason a mixin was rejected (`D16`).
- Cost: a dead entry is collected at the next frame end, not at the instant of death, so a residency number read inside
  that window still counts it. Every public reader of the numbers runs a walk under the same lock, so the window is one
  frame and matches the timing residency already had.
- Deleted with this decision: `hostHoldsLiveCopy`, the `ProgramCensus` (a reused census vector rebuilt per sweep), and
  the BUILD inside `releaseContent`'s object overload. The entry no longer owning the value is what lets all three go.

## Reopening conditions

Any one of these means this decision has to be revisited:

- a **fifth** value outside the four has to be watched by a table (then the minting has to be moved, not copied);
- a consumer needs the death **at the instant** it happens rather than at its next walk - the answer is still a read of
  the cell from a thread that already runs, never a callback from the destructor (the rule this ADR exists for);
- a weak handle becomes necessary for a reason other than these tables (then `D4`/`D3` are re-priced, not silently
  adopted).

## Evidence

- `LeaseTest.EveryHolderOfOneCellSeesTheDeathAtOnce` (N holders, one death, the value's count untouched),
  `LeaseTest.GoneIsStatedBeforeTheOwnersMembersAreDestroyed` (the destructor-body rule),
  `LeaseTest.AHolderMayAskFromAnotherThreadWhileTheOwnerDies` (the thread contract, and the same case under TSan).
- `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue` (`T6`): two devices over one geometry and one program,
  the host's last reference dropped on a third thread while both frame, both ledgers at zero afterwards and both still
  drawing. Red on both devices when an entry holds the value again.
- `VkResidencyTest.ContentTheHostNoLongerHoldsLeavesResidencyBehind` (a closed document's uploads and pipeline leave),
  `VkResidencyTest.ASupersededShapeLeavesTheResidencyItReplaced`, and
  `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` (the lookup, not the sweep, refuses a row whose
  value ended before a later texture took its address).
- `VkBuiltinProgramTest.AnInstanceStreamNamesItsBufferAndEndsWhenItDies` and
  `VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes` (the same rule for the upload table).
