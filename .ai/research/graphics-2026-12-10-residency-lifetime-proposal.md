# Residency lifetime: a death the value states, a framework lease that carries it, bindings that count the readers

> **Status**: draft, fourth revision. **All four batches (`B0`, `B1a`, `B1b`, `B2`, `B3`) are implemented and green**;
> the design is stated in `../design/vk-backend.md` 2.25 and `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`,
> and this page is the argument behind them.
> **Last verified**: 2026-12-10; every code line cited was read at this tree state, and the `Lease` cases named in `§8` run.
> **Scope**: the lifetime and identity half of GPU residency in the `graphics` module and `gfx_backend_vk`: when a
> cached entry ends, how a value's end is learned, and how readers are counted. It does **not** change the
> content/record seam (kept), the byte-vs-shape revision split (kept), per-device handles (kept) or rendering.
> **Sources**: `Lease.hpp`, `LeaseTest.cpp`, `RenderEngine.cpp`, `Buffer.hpp`, `Geometry.hpp`, `ShaderProgram.hpp`,
> `Texture.hpp`, `DescriptionCache.hpp`, `ContentCaches`, `ContentImages`, `ContentId.hpp`, `Device.cpp`, and the tests
> named in `§8`.
> **Backlog**: `../backlog/graphics.md` `T97`–`T105`; `T98` is the item this design closes.
> **Revisions**: `review 43` found the defects; `review 44` proved the first mechanism deadlocks and moved it to a
> retirement queue; the third revision dropped the queue as well - **death records, it does not call** - and put the
> capability in `RefCounted` (`watch(WatchablePtr)` + one block pointer) with a hand-rolled subscription type. This
> revision keeps the first half and replaces the second: **the capability is the framework's own `Lease`**
> (`base/core/sdk/vine/Lease.hpp`), so there is no second counted object, no block header, no new verb on the root, and
> `N` holders cost `N` handles over ONE cell with no list to walk (`§2.2`, `§7 D8`/`D15`).

## 1. Overview

### 1.1 Problem and Background

Review 43 walked five transitions a dynamic scene makes to a geometry/buffer and found the update path sound and the
reclamation path unsound at its edges. The root is one sentence: **a cache entry's single `intrusive_ptr` does two
unrelated jobs.**

1. **validity** - it holds the immutable value (the description, the program description, the `Texture`) so its own
   bindings stay describable, and it holds the bytes' `Buffer` so its `(address, revision)` key stays an identity;
2. **liveness** - because that hold is all the value's refcount can see, "nobody outside the caches names this any
   more" was inferred from the **same counter**, which also counts the host, published snapshots, held command lists
   and a second device's entry.

Everything review 43 called `F1`/`F2`/`F3`/`F6` falls out of (2): two devices each hold their own entry, so each sees
"somebody else" and neither reclaims (`F1`); release cannot name a superseded revision, so it builds the current one
just to look itself up (`F3`); release cannot find the holders without walking the whole table (`F6`); and the walk
missed one kind of binding - the instance slice (`F2`).

**Why the counter cannot be repaired instead.** A walk can only *read a counter*, and the counter of a shared value
necessarily contains the cache's own shares. Subtracting them is arithmetic over entries the cache does not own: one
device cannot subtract another device's entry (`F1`), and a per-device address→count is the ordering invariant `D12`
already rejects. So there are exactly three homes for the observation a table needs - **in the object, in a side table
keyed by address, or in the identity** - and a table that must notice a death picks one. This design picks the object,
for the four values a cache is keyed by: it is the only home that adds no registry and no second key.

**Why the tree already has the home.** `vn::Lease<T>` is `base/core`'s answer to exactly this question - "is the thing
I borrowed still there" - with one shared `detail::LeaseCell<T>`, an owner that states its own end, and a holder that
asks. `RenderEngine` is its owner today and six types hold its lease (`OutputRegistry`, `PassRegistry`, `SceneView`,
`DiagnosticsHandle`, and the frame-area handles). The capability was never missing; what was missing was the *frame* for
it: the cell's target was a plain pointer, so a holder on another thread could not ask. `B0` (this batch) made the cell
an atomic control block and stated the thread contract; the residency tables are its second consumer.

### 1.2 Goals

- **`G1` / `G4`**: one mechanism per question. Identity is a value + revision; validity is a hold; liveness is the
  framework's lease. An entry ends because a *fact* was stated, not because a counter looked right.
- **`G10`**: no per-frame cost. The death is one release store per watched value on the thread that destroys it; the
  frame head and the recording path are untouched, and a walk that already exists reads one acquire load per entry.
- **`G11`**: a lifetime failure is locatable - a leak is "an entry whose lease answers nothing and nothing collected
  it", and the rule that makes the announcement timely is one line at the top of a destructor body, not an ordering
  convention.
- **`G8`**: no new concept without a consumer. The four values a table is keyed by gain a cell and a `lease()`; the
  entries gain one field; nobody gains a type.
- Close `F1`/`F2`/`F3`/`F6` **by construction**; keep `F4` as one local check and `F5`/`F7` as orthogonal items.

### 1.3 Non-goals

- Not `F7`: uploads stay whole-buffer per `(address, revision)`; dirty ranges are a separate, measured item.
- Not `F5`: a refused fill keeps its current "remembered per entry+revision" policy; whether a memory-caused refusal
  retries is a policy question, not a lifetime one.
- Not a residency budget, time window or eviction manager (`ADR-2026-11-10`'s decision stands).
- Not the value/snapshot seam, nor the revision split: a byte edit announces on the `Buffer`, a shape edit on the
  `Geometry`; OSG's own `dirty` flags validate that split.
- Not one GPU copy per value across devices: two devices have two handles by definition.
- Not a second base, a policy template, a public `Watchable`, or an observer list: the capability is the existing
  `Lease` (`§2.2`, `§7 D8`/`D15`), and a value nobody leases pays one `shared_ptr` member and nothing else - no
  allocation, no block, no lock, no list.

### 1.4 One-paragraph Conclusion

Give every value a cache can be keyed by **one way to state its own end** - the framework's `Lease`, whose cell the
owner announces from its destructor body - let cache entries **hold a lease of the value** instead of **holding the
value alive**, keep holding only what an entry truly needs to bind (the bytes' `Buffer` and its own device handles), and
maintain "who reads these bytes" as explicit **bindings** that the device entry itself owns. Then a superseded, replaced,
removed or destroyed value states its end once - one release store, no callback, no lock, no allocation, no list - and
every device that cached it stops answering for it at its next walk. Four per-table sweeps become four "is this entry's
lease empty?" checks (plus one staleness comparison for the stream pool); the `ProgramCensus`, `hostHoldsLiveCopy` and
the release-time BUILD all disappear; and `N11` / `ADR-2026-11-09` are superseded by "an entry answers only while its
lease names the value, so a reused address cannot serve a dead entry".

## 2. Design Points

### 2.1 A death is a fact the value states, and nobody is called

- **What it is**: a watched value announces its own end into the cell it minted (`detail::LeaseCell::announceDead()`),
  and every lease it handed out reads "no target" from that moment. The whole death act is one `std::atomic<T*>` store.
  Nothing is notified, nothing is queued, nothing is walked.
- **Why**: `G1` (one question, one mechanism), `G4` (a release means one thing), `G10` (one store per value on the
  destroying thread, not `O(entries)` per frame). It is the industry's shape minus the callback: COM's control block and
  OSG's `DeleteHandler` both know the last release, and both put the *action* somewhere the destructor is not.
- **Boundary**: the cell decides **liveness only**. It says nothing about validity (an entry's handles are its own) and
  nothing about when the *GPU* objects may be destroyed - that is still the retirement park.

### 2.2 The capability is the framework's own lease, not a new type

- **What it is**: `vn::Lease<T>` with its `detail::LeaseCell<T>` (`base/core/sdk/vine/Lease.hpp`). The owner keeps one
  `std::shared_ptr<detail::LeaseCell<T>>` member, calls `announceAlive(this)` in its constructor and `announceDead()` as
  the first statement of its destructor body, and mints `Lease<T>(cell_)` from `lease()`. A holder keeps a `Lease<T>`
  and asks `get()`; a null answer is the death. Each of the four watched values gains those **three lines and one
  member**; each table entry that is keyed by the value gains **one `Lease` field**.
- **N holders, one cell, no list**: every lease of one owner is a handle over the same cell, so the first lease allocates
  it and the rest share it. There is no registration, no unregistration, no per-holder node, and the death costs one
  store however many hold it. A holder that stops asking simply drops its handle - which is exactly what a cache needs,
  because an entry also ends for reasons that have nothing to do with the value (a new revision, an eviction, a device
  reset), and under a list those endings would have to unregister or leak their node until the value dies.
- **Why**: `G1`/`G6` - the framework already owns this concept, `RenderEngine` already mints it, and six types already
  hold it; a second type (`Watchable`, the third revision) would be two answers to one question and two implementations
  of one counted object. `G14` - "who may ask whether I ended" is a fact of the object, and the cell is the object's.
  `G8` - no new vocabulary: the four values gain three lines each and the entries one field.
- **Boundary**: `Lease` never keeps the owner alive (it touches no reference count), the cell answers liveness only, and
  `Object` / `intrusive_ptr` / `raw_ptr` keep their meanings.
- **Note on the name**: `Lease` / `detail::LeaseCell` are the names the tree already uses, and the pair reads like the
  one beside it - `CancellationSource` mints, `CancellationToken` is held; `owner.lease()` mints, `Lease<T>` is held. The
  owner-side mixin that would remove the three lines is priced and rejected in `§7 D16`.

#### 2.2.1 Who is watched, counted from the module's own tables

The capability exists in `base/core`; what matters is which values a table's key names, because only those are ever
leased. Every candidate in the module, checked against the table it would serve:

| Candidate | What keys it today | Leased? | Why |
|---|---|---|---|
| `GeometryDescription` | `geometries`, by `const GeometryDescription*` (`ContentCaches.cpp:221`) | **yes** | the entry's key is the value; and `Geometry`'s death destroys its cached value, so one event covers "revision superseded" and "object gone" - the geometry itself needs none |
| `ShaderProgramDescription` | `programs`, by `ProgramKey` (`:219`); its pipelines by `ContentRef` (`:244`) | **yes** | same shape; the pipelines can no longer be found once the description is gone |
| `Texture` | `textures`, by `const Texture*` (`ContentImages.cpp:694`) | **yes** | an `Object`, one entry per revision, and nothing stands between the key and the object |
| `Buffer` | `streams`, by `StreamKey{address, revision}` (`:240`) | **yes** | the entry holds a **lease** of it: the buffer is the only thing that can say "nobody can ask for these bytes again", and it must not be kept alive in order to ask (`§2.3`) |
| `MaterialValues` / `MaterialDescription` | no table | **no** | values are packed into each draw's uniform buffer; the `MaterialValues` arm of `Device::releaseContent` drops nothing |
| `Geometry`, `ShaderProgram`, `Node`, `Scene`, `Object`, `Window`, `Camera`, the three engines | no table | **no** | an object is not a key; the value it produces is, and that value carries the cell. `RenderEngine` already mints a lease for a different reason (its handles outlive it) |
| `RenderTarget` | `TargetTable` | **no**, and out of scope | it has its own handle rule and a frame gate, and no host-drop sweep to replace |
| `FrameHead`, `FrameBuilds`, `DrawItem`, `GeometryEntry`, `StreamEntry` | - | **no** | these are plans and caches, not subjects; an entry holds one lease, never a cell |

So: **four values mint a cell today, out of the 26 types `RefCounted` covers** - the other 22 pay nothing at all, not
even a pointer, because the cell is the four types' own member and not the counter's. The backend change is per entry,
not per type: each table entry gains one lease field.

### 2.3 No refcount decides anything any more

- **What it is**: a stream entry ends on exactly four facts: **its buffer's lease answers nothing**, **the buffer's
  revision moved past the entry's** (`entry.revision != source->revision()`), **a host release** of the buffer or of a
  geometry that bound it, or **its geometry entry being revoked**. `use_count()` is never consulted:
  `hostHoldsLiveCopy` is deleted, and the stream walk becomes a staleness comparison (`§2.5`). **The entry holds a
  lease, not the buffer** - a share would keep the buffer alive for as long as the entry exists, so "the host dropped it"
  could never be observed, which is exactly what the deleted arm had to infer from a count. `N11` is superseded: the
  address is no longer pinned by the entry, and what replaces the pin is the lease plus `C8` - every lookup and the
  sweep ask it, so a row whose buffer ended is never served even when a later `Buffer` sits at the same address
  (`VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes` is the witness, and it passes through
  the lookup's stale-row withdrawal, before any sweep).
- **Why**: `G10`/`G1`. The arm being deleted is a *cache policy* ("keep the bytes while the buffer they mirror is
  alive"), and the policy is right - what is wrong is that a counter cannot subtract another device's entry. Both
  substitutes fail, and that is the load-bearing comparison: dropping the arm without a replacement re-uploads every
  **persistent instance buffer once per frame** (between frames its only holder is the table, so it is collected at
  every frame end), and a per-device address→count (`D12`) is the ordering invariant `D2` already rejects. The buffer
  can state its own end, so nothing has to be counted.
- **Boundary**: leasing a `base/core` value is the one place the backend reaches below `graphics`, and `Buffer` is the
  only such value. The cost is one cell per *leased* buffer (`§2.2`, `P7`); the alternatives are priced in `§7`
  `D3`/`D12`.

### 2.4 Readers are bindings - the geometry's own readers, and only those

- **What it is**: a geometry entry records every stream its description names - vertex channels and primitive indices -
  and the entry releases them when it is replaced, withdrawn or revoked. Releasing one geometry therefore drops exactly
  its own bindings; an upload shared with another geometry survives while that other binding names it.
- **Why**: `G1`/`G12` (the binding is the reader, and the code says so), and it closes the channel half of `F2`
  structurally: there is no shape walk that can forget a kind.
- **Boundary**: the **instance slice is deliberately not a binding**. It is a draw argument
  (`command.instance_transforms`), and two draws of one geometry revision may carry different instance buffers, so an
  instance field on a revision-keyed entry would be re-published per draw (an allocation on the recording path, `R1`)
  and would answer one draw with another's bytes (`D13`). Its upload lives because its **buffer** lives, and the frame
  that resolved it borrows it for the frame's life - exactly the lifetime it has today. "One upload per
  `(Buffer, revision)`, shared by every reader" (`T74`) is unchanged.

### 2.5 One walk, one question: is this entry's lease empty?

- **What it is**: the four frame-end walks survive and each asks its own one-line question. Streams:
  `entry.source.get() == nullptr` **or** `entry.revision != source->revision()` (and a stale binding is cleared
  copy-on-write, the replacement `dropUploads` already uses). Geometries, programs (with their pipelines) and textures:
  the lease check only. The `ProgramCensus` is deleted; `useCount()` is gone from all four.
- **Why**: `G8`/`G10` (the walk has exactly one consumer and costs one acquire load per entry, which it already paid),
  `G11` (the rule is one comparison a test can state), `G1` (every entry answers "did my value end?" the same way).
- **Boundary**: the walk reads only what the entry holds and never content, never a count, never a description. Every
  lookup validates the lease too (`C8`), so a walk that has not run cannot serve a dead entry.

### 2.6 Release reads the cached value and touches one entry

- **What it is**: `releaseContent(Geometry | ShaderProgram | Texture)` revokes the entry of the value the object
  **already has cached** - a read (`DescriptionCache::peek`, plus a cached-value read for a revision the cache still
  holds), never a build - and drops its bindings. `releaseContent(Buffer)` keeps its meaning: that buffer's uploads
  leave and every binding of them becomes a hole.
- **Why**: `G3`/`G4` (the verb reads like its name: "release what this object has resident"), and it closes `F3`
  (build) and `F6` (full-table walk) by construction.
- **Boundary**: release is not "destroy content": the object and its revision survive and the next use rebuilds
  residency (the existing promise, `graphics-content-lifecycle.md` `F1`–`F4`). Release is **per device** (`C7`); a
  value's death reaches every device, a release reaches the one it was called on.

### 2.7 Why the death path must not enter the cache

- **What it is**: the death act is `announceDead()` - one release store - and nothing else. The rejected shape - "the
  dying value notifies each device, which revokes on the spot" (or its queue-carrying form, `D14`) - is not merely
  heavier: it is **wrong in this tree**, for three reasons that were each measured by reading the call sites.
  1. **It re-enters a lock the caller holds.** `detail::DescriptionCache::get` assigns its cached pointer under its own
     mutex (`DescriptionCache.hpp:100`), and the frame head calls `ShaderProgram::description()` /
     `MaterialValues::description()` **while holding the device cache lock** (`Device.cpp:1949` with
     `ContentCaches.cpp:1544`, `:1660`, `:2168`). The value's last release therefore happens on a thread that already
     holds the lock a "revoke now" callback would take: a non-recursive `std::mutex` re-entered.
  2. **Across threads the same pair is an ABBA.** A host editing content holds the content mutex and would block on the
     cache; a frame head holds the cache and blocks on the content mutex.
  3. **It calls client code from a destructor**, which the repo's callback rule forbids
     (`.github/copilot-instructions.md`, "Callback Lifetime"), and which cascades: `~GeometryDescription` releases its
     channels' `Buffer`s, so one destructor chain can destroy several watched values in a row - each one entering a
     device cache under a lock in the rejected shape.
- **Why**: `G10`/`G11` (no lock on the frame path, no lock order to argue) and `G3` (a destructor does one small
  thing). Stating the fact is enough because the *information* only exists there; acting can wait for a place that
  already holds the right lock.
- **Boundary**: the cell is the whole contract. No callback, no sink, no queue, no `weak_ptr`, no lock.

### 2.8 The destructor order: the announcement is in the body, and why a base cannot carry it

With `Lease`, the announcement is a statement whose position the owner chooses, and the position is the design:

```
RenderEngine::~RenderEngine()          body: teardown() ... announceDead() -> then every member dies
GeometryDescription::~...              body: announceDead()       -> then revision_, channels_, primitives_
Buffer<T>::~Buffer                     body: announceDead()       -> then data_, revision_, editing_
```

- **It is the first statement of the body**, so it precedes the destruction of every member the owner owns. That is the
  whole rule, and it is checkable by reading one line (`P2` is forgetting it).
- **A base class cannot carry it.** A base destructor runs AFTER the derived members are destroyed, so the cell would
  keep naming an object whose members are gone - and a holder asking during a cascade (`~GeometryDescription` releasing
  a channel's `Buffer`) would get "alive" from a half-destroyed value. The third revision could argue this away because
  the act read no member; it cannot argue away the *holder's* answer. So the announcement stays where the language lets
  it happen earliest, which is the owner's own body.
- **A member cannot carry it either** without reinstating the convention `§2.8` exists to avoid: a last-declared member
  is destroyed first and would work, and adding one field above it silently inverts the promise. `§7 D16` prices the
  mixin and rejects it.
- **What a holder may do with an answer** (`P8`): a non-null `get()` says "alive at the load". Only a thread that has
  quiesced the owner's other users may dereference it; the sweep only ever acts on the empty answer, which is why the
  cross-thread use is safe (`Lease`'s own `@warning` states this, and `T7` is its witness).
- **Cascades are safe**: `~GeometryDescription` can destroy several `Buffer`s, each announcing into its own cell -
  atomic stores on the dying thread, no locks, no callbacks, no reentrancy.
- **Both death orders work**: cache first - the entry's handle is dropped, the cell's count falls, and the value later
  announces into a cell nobody reads; value first - the announcement is visible, the entry is collected at the next walk
  and drops its handle there. There is no `unsubscribe`, so there is no "unregister in a destructor" trap.
- **Layout**: a watched value grows by one `std::shared_ptr` (16 bytes) plus one cell allocation (see `P7`). The 22
  types that are never leased do not change layout at all - which is what the third revision could not offer.

### 2.9 Frames keep what they name; the table keeps nothing the frame does not

- **What it is**: the frame's `DrawItem` holds the description / program description / material texture strongly (the
  value channel), and the frame's `borrow` holds the entry through the watermark. The entry itself keeps no share of
  the value it describes; the *use* of an entry always happens with the frame's own value in hand
  (`planCommand(command, ...)` passes `command.geometryDescription()`).
- **Why**: `G10` (the two lifetimes are the two that actually exist: "this frame is reading it" and "the content
  exists"), `G12` (the value channel already carries the lifetime; a second hold is what created the ambiguity).
- **Boundary**: a table must not read its value after creation. A `StreamEntry` keeps its **buffer** by design (its key
  is the address), which is a field of the entry, not a read of content.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | A watched value states its own end | destructor body calls `announceDead()`; one release store; no callback, lock or allocation | landed (`B0`, `B1a`, `B1b`) |
| F2 | An entry ends at the walk that sees an empty lease | geometry/program+pipelines/texture entries, plus a lookup that validates | landed (`B1b`) |
| F3 | An upload ends with its buffer | buffer death, revision move, host release, or its geometry entry's end, and a stale binding cleared by the walk | landed (`B1a`, `B2`) |
| F4 | Readers are bindings, and only the geometry's own | entry owns channel/index bindings; a draw's instance slice lives with its buffer, a primitive's with the shape | landed (`B2`) |
| F5 | Release reads the cached value | `peek`, no build, one entry, its bindings | landed (`B2`) |
| F6 | Two devices, one value, one lease each | both reclaim at their own next walk | landed (`B3`) |

### 3.1.1 F1 A watched value states its own end

- **Behaviour**: the value keeps one `shared_ptr<detail::LeaseCell<T>>`, announces `alive` in its constructor and
  `dead` as the first statement of its destructor body, and mints `Lease<T>` from `lease()`. `Lease::get()` answers the
  value while it lives and `nullptr` afterwards; there is no other query.
- **Constraints** (`C1`, `C2`): the act reads no member of the value, takes no lock, allocates nothing, and calls
  nothing; the cell is shared by every lease the value hands out and by nothing else.
- **Requirements** (`R1`): no allocation and no lock on any frame path; the cell is allocated once, when the value is
  constructed.
- **Acceptance** (`T1`): `LeaseTest.EveryHolderOfOneCellSeesTheDeathAtOnce` (N holders, one death, the value's
  `useCount()` untouched) and `LeaseTest.GoneIsStatedBeforeTheOwnersMembersAreDestroyed` (the body rule), plus a
  per-type case that a watched value's own destructor answers what `T1` asserts.
- **Caveats** (`N1`): `lease()` must be called while the caller can still reach the object (a strong reference, or the
  same thread that owns it) - the cell answers "is it alive", it never makes a stale address usable.

### 3.1.2 F2 An entry ends at the walk that sees an empty lease

- **Behaviour**: a geometry entry, a program entry (with its pipelines) and a texture entry each hold one lease; the
  frame-end walk erases the entry whose lease answers nothing and parks its handles through the existing
  `releaseLater`. `releaseContent` runs the same body directly, and every lookup treats an empty lease as
  "not resident".
- **Constraints** (`C8`): an entry whose lease is empty is never used, whether or not the walk has run.
- **Acceptance** (`T2`): an entry for a description that loses its last outside share is gone at that frame's end, with
  its uploads/objects parked; a held `DrawPacket` keeps it (the `ASupersededShape` case); a program's death retires its
  pipelines; a texture's death retires its image; a lookup that happens *before* the walk rebuilds instead of serving
  the dead row (the mutation).
- **Caveats** (`N3`): between the death and the walk the row is still in the table and still counted - `P9` is that
  window, and every public reader of the numbers runs a walk, so only a hypothetical lock-free reader could see it.

### 3.1.3 F3 An upload ends with its buffer

- **Behaviour**: a stream entry ends when its buffer's lease answers nothing, when the buffer's revision moves past the
  entry's, when a host releases the buffer or a geometry that bound it, or when its geometry entry is revoked. A stale
  binding is cleared copy-on-write in the same walk, so its upload becomes collectable at that frame end.
- **Constraints** (`C4`): no liveness decision reads a refcount; the copy-on-write replacement preserves the entry a
  recording frame already borrowed.
- **Acceptance** (`T3`): five edits over five drawn frames leave one upload (existing case, unchanged); an edit followed
  by a frame that does not draw the geometry leaves the superseded upload gone by that frame end (the `F4` witness
  review 43 could not find); a **persistent instance buffer drawn every frame is uploaded once**, not once per frame
  (the `G10` regression the deleted host arm would have caused).
- **Caveats** (`N2`): a stream entry's holders are {table, bindings, frame leases}; the count is never consulted, only
  the cell and the revision.

### 3.1.4 F4 Readers are bindings, and the instance slice is not one

- **Behaviour**: a geometry entry's binding list holds channel bindings (offset, count) and index bindings (first
  index, count); replacing or withdrawing the entry releases all of them. The instance slice is a draw argument: its
  upload is kept by its buffer's life and borrowed by the frame that resolved it.
- **Constraints** (`C9`): a field of a revision-keyed entry describes that revision, never one draw.
- **Acceptance** (`T4`): releasing a geometry whose primitive carries an instance stream leaves the instance upload to
  its buffer's life (it leaves when the buffer dies or its revision moves - not when the frame ends, and not when the
  geometry is released); releasing one geometry of an arena leaves the shared channel upload to its other reader;
  releasing a `Buffer` still holes exactly the bindings that named it.
- **Caveats** (`N5`): releasing an `Object` no longer evicts a shared arena's upload (behaviour change, re-pin the
  existing case); `F27`/`F28` are unaffected - hiding does not change bindings.

### 3.1.5 F5 Release reads the cached value

- **Behaviour**: the verb asks the object for the value it has cached (never a build) and revokes that entry; with the
  lease in place no *live* superseded entry can exist, so "the current revision" is the only one a release could
  need.
- **Constraints** (`C5`): the read is under the description cache's lock, may run on any thread, and allocates
  nothing.
- **Acceptance** (`T5`): releasing a geometry that was never drawn builds nothing and answers "nothing resident"; the
  release-then-edit-then-release sequence releases both shapes.
- **Caveats** (`N6`): a superseded entry that a frame still holds is not revoked by this verb - it is waiting for its
  lease, and it leaves at the walk. The accessor is additive and documented as a read.

### 3.1.6 F6 Two devices, one value, one lease each

- **Behaviour**: each device's entry holds its own lease; the value announces its end into the one cell both read, so
  both entries answer nothing at their next walk. No device knows another exists.
- **Constraints** (`C6`): no shared accounting, no cross-device registry, no process-global table.
- **Acceptance** (`T6`): two `RenderDevice`s draw one `Geometry`, the host drops it on a third thread while both frame,
  and both residency ledgers read zero at their next frame end; the mutation (one device leasing only) leaves the
  other's row. **Landed (`B3`)** as `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue`, red on BOTH devices
  when an entry holds the value again (the pre-`B1b` shape): a device-side share keeps the description alive, so neither
  lease empties and neither row leaves - which is the defect stated from the other side.
- **Caveats** (`N7`): two devices still upload the bytes twice - the design fixes *when an entry ends*, not how many
  copies exist.

## 4. Public Interface

| Where | What changes | What does NOT change |
|---|---|---|
| `base/core`: `Lease` + `detail::LeaseCell` | the cell's target is `std::atomic<T*>`, with the owner-side verbs `announceAlive(raw_ptr<T>)` / `announceDead()` and the reader `target()`; `Lease::get()` reads it with acquire | `Lease`'s surface (`get`, `operator bool`, the private mint), its ownership rule (never counts the target), `detail::LeaseCell`'s `detail` status |
| `Buffer` (`base/core`) | one cell member, `announceAlive`/`announceDead`, `lease()` | its fields, its API, `Edit`, `BufferSlice`, its value semantics |
| `GeometryDescription`, `ShaderProgramDescription` (`graphics`) | the same three lines and one member | their fields, constructors, value semantics |
| `Texture` (`graphics`) | the same | its fields and API |
| `Geometry` / `ShaderProgram` / `Texture` | one additive cached-value read for the release verb | existing accessors; `description()` stays a build-on-miss read |
| `RenderDevice` / `RenderEngine` | nothing (`RenderEngine` already mints its lease) | `releaseContent(Object)` and the two `Buffer` overloads keep their signatures |
| backend | each table entry holds one `Lease` | `StreamKey`, billing order, park, `ReleaseContent` semantics for `Buffer` |

No second base, no public subscription type, no `intrusive_ptr<GraphicsObject>`, no id registry, no `shared_ptr` in any
value type, no callback registry, no observer list. The one addition to `base/core` is a memory order and two verb
names on a `detail` cell that already existed.

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- **C1** A value's announcement (`announceDead()`) reads no part of itself: no member, no `useCount()`, no virtual call,
  no allocation, no lock. It runs as the first statement of the destructor body.
- **C2** The cell is shared by the value's own leases and by nothing else; there is no unsubscribe, so no destructor
  unregisters anything, and an entry that ends for a non-death reason just drops its handle.
- **C3** An entry keeps no strong share of a watched value - not the description, not the `Texture`, not the `Buffer` -
  because that share is what would make the lease answer "alive" for as long as the entry exists. It keeps the lease,
  the scalar facts its key and its bindings need (the revision), and its own device handles.
- **C4** No liveness decision reads a count; the stream walk compares the entry's revision with the held buffer's.
- **C5** Release reads a cached value; it never builds one.
- **C6** No cross-device accounting of any kind.
- **C7** Release is per device (the one the verb was called on); a value's death reaches every device that leased it.
- **C8** An entry whose lease answers nothing is never used, whether or not a walk has run.
- **C9** A field of a revision-keyed entry describes that revision, never one draw.

### 5.2 Requirements (R#)

- **R1** No allocation, lock or extra copy on a frame head or on the recording path.
- **R2** A frame that has resolved an entry keeps it through the watermark regardless of a death landing meanwhile.
- **R3** A device torn down while values are alive leaves no key `Uploading` and no entry naming a dead value.

### 5.3 Invariants (N#)

- **N1** One lease per entry per value; a lease is minted by the value, so no caller can invent one.
- **N2** A stream entry's holders are exactly {table, bindings, frame leases}; its count is never consulted.
- **N3** No entry answers for a value whose cell reads empty.
- **N4** A watched value allocates its cell exactly once, in its constructor; a value that is never watched pays no
  cell at all, because the cell is the watched types' own member and not the counter's.

## 6. Caveats and Traps

| # | Trap | How it fails | How to detect | How to prevent |
|---|---|---|---|---|
| P1 | Reintroducing "notify on death" | a callback from the destructor re-enters the cache lock the frame head holds, or forms an ABBA with the content mutex; one destructor chain can hit several devices | `T9`: a frame head describing revised content; mutation: make the announcement call a sink that takes the cache lock → the case hangs | `C1`: the act only stores a pointer; a review rejects any sink shape (`D14`) |
| P2 | A destructor body that forgets `announceDead()` | the cell keeps naming an object whose members are being released, so every holder keeps reading a non-null answer for a dead value - the exact dangling read the type exists to prevent | a watched value destroyed while a lease is held, then asked (`T1`'s per-type case); ASan catches the dereference a holder makes of that answer | the announcement is the first statement of the body, next to a comment that says why (`RenderEngine.cpp` is the precedent); `P7`'s layout does not save you, the body does |
| P3 | A held `DrawPacket` names a superseded shape | the entry must stay while the packet lives | `ASupersededShape` with the held list | by construction: the packet's value share keeps the value (and its cell) alive |
| P4 | A buffer dropped from a shape loses its upload | re-binding re-uploads once; a host that expected a cache hit pays it | a residency row that drops on re-bind | document it; the row is no longer a leak, because the buffer's death collects it |
| P5 | A refused fill | unchanged; it must not look like a lifetime bug | the refusal episode + `T101` | keep `F5`'s policy separate from lifetime |
| P6 | Whole-buffer upload | unchanged (`F7`) | `T103` | out of scope |
| P7 | The cell is one allocation per watched value, paid at construction | `Buffer` is the hot one: every buffer pays a `make_shared` even if the device never uploads it, and a modelling session builds buffers in the thousands | **measured 2026-12-10**: 7-8 ns per cell, against 215-265 ns for a 48 KB `Buffer`'s construction (~3 %) and 27 ns for a 256-float one (~26 %); `Buffer` is the only watched value whose population is large | accepted as measured (`T105`); if a host profile shows it, the lazy variant is a change INSIDE `Lease` (the owner holds one atomic pointer, the cell is allocated on the first `lease()`) - not a second type, and not a per-call-site workaround |
| P8 | Reading a lease as if it pinned the value | a non-null `get()` says "alive at the load"; another thread may destroy the value before the caller uses it, and the caller then holds a dangling pointer - the very defect `Lease` was introduced to close elsewhere | the same case that catches `P2`; TSan does not catch a use-after-free that ASan would | the sweep acts on the EMPTY answer only; a caller that must use the value holds its own strong reference (`Lease`'s `@warning`) |
| P9 | A row that is dead but not yet collected | a host that drops content and reads a ledger between frames sees the row until the next walk | a release followed by a ledger read with no frame between | all public readers of the numbers run a walk under the same lock; the window is one frame and equals today's timing |

## 7. Rejected Options

| # | Option | Why not | `G#` |
|---|---|---|---|
| D1 | `ResidentGroup` shared hold + weak registry (review 43 §9.3) | correct, but substitutes for the missing event: a record, a registry and weak semantics to answer what the value can answer | violates `G1` (a second lifetime mechanism), pays `G7` |
| D2 | Address→count table | same as D1 with an ordering invariant (count down before the share) that a later edit can break | `G11` |
| D3 | `(id, revision)` keys + a process lifetime registry | the identity infrastructure exists (`ContentRef`, a generation-checked `ContentRegistry`, and the pipeline table is keyed by it), so this is not implausible - it is rejected because the liveness query is `ContentRegistry::alive()`, which takes the PROCESS-GLOBAL registry lock and is documented "once per content object lifetime, never per frame" (`ContentId.hpp`), while a walk is per entry per frame; and `Geometry` has no id at all. A key would also need a second liveness rule (id gone vs revision superseded) where one cell answers both | `G10` (a global lock on the reclamation path), `G1` (two rules for one question) |
| D4 | Weak reference on `RefCounted` | not because the mechanism cannot express the event - `shared_ptr`'s control block and Boost's `intrusive_ptr_target`/`weak_intrusive_ptr` both can, and this repo already uses `shared_ptr` + `weak_ptr` for `StreamEntry` and the retirement park. It is rejected on HOME and CARDINALITY: the pointer would be paid by every reference-counted object (26 types, `Node` among them) to serve four, and a weak handle answers "is it alive?" when what a table needs is "did it end?" | `G14`, `G10`, `G8` |
| D5 | `shared_ptr`-owned values | same counting problem; control block per object including every transient buffer; 16-byte handles in every `DrawItem`/`BufferSlice`; overturns the repo's intrusive rule | `G10`, `G4`, `G6` |
| D6 | A public `GraphicsObject` base (virtual dtor, identity + notice) | a second "object" root beside `Object`; descriptions are values, not objects; `Buffer` cannot join; enables the type-erased tables `StreamEntry` rejected | `G1`, `G13`, `G6` |
| D7 | The capability on `Object` | a cell on every scene node for a mechanism four values need | `G14`, `G10` |
| D8 | The capability as a verb on `RefCounted` (`watch(WatchablePtr)` + one block pointer), the third revision | it works, and it makes the announcement automatic - but it puts a pointer on all 26 root-tied types to serve four; it adds a **second counted object** beside `intrusive_ptr` (the block needs its own count, its own header, its own ADL friends), which is two implementations of one idea (`G1`); and it grows the root's API for a capability the framework already provides as `Lease`. The one thing it buys - an announcement that cannot be forgotten - is restored by `C1`'s placement rule and pinned by `T1` | `G14`, `G1`, `G6`, `G8` |
| D9 | `releaseAllContent()` | hides the symptom; the probe stays | `G11`, the "fix the cause" rule |
| D10 | OSG's live rendering | removes the content/record split (the threading ADR); a far larger loss than the event | `G5`, the threading ADR |
| D11 | Time window / epoch sweep | a number nobody can defend; already rejected by `ADR-2026-11-10` | `G4`, `G11` |
| D12 | A per-device address→count beside the stream table | the only way to subtract a device's own shares, and it needs the count decremented before the share is released - the ordering invariant `D2` was rejected for, now in a second place | `G11`, `G1` |
| D13 | An `InstanceBinding` field on the geometry entry | the instance buffer is a draw argument: two draws of one revision may carry different buffers, so the field would be re-published per draw (an allocation on the recording path) and would answer one draw with another's bytes | `G14`, `G10`, `R1` |
| D14 | Announce-then-retire-queue (notify on death, reclaim at a drain) | the second revision of this page: correct in isolation, but the notification is a call from a destructor - it re-enters the cache lock the frame head holds (`§2.7`), forms an ABBA with the content mutex, and cascades through one destructor chain. A queue at the cache does not remove the call, it only moves it | `G10`, `G11`, the callback rule |
| D15 | An observer list on the owner: `mutex` + `vector<shared_ptr<Token>>`, or an intrusive lock-free stack of subscriptions | the shape this question is usually answered with, and both fail on the same three facts: the death becomes `O(N)` inside a destructor (and takes a mutex there); a holder that ends for a reason other than the value's death (a new revision, an eviction, a device reset) must unregister or leak its node until the value dies; and a lock-free stack has no back edge, so a middle entry cannot be removed at all. The shared cell makes all three disappear - one store, no lock, and dropping the handle IS the unsubscription (`§2.2`) | `G10`, `G11`, `G7` |
| D16 | An owner-side mixin (`LeaseSource<Derived>` as a base, or as a member) that announces automatically | a base destructor runs after the derived members (the announcement would be late - `§2.8`), and a member works only if it is declared last, which is precisely the declaration-order convention `§2.8` exists to avoid: one field added above it inverts the promise with no compile error. Three explicit lines at the top of a destructor body are cheaper than a convention a later reorder breaks | `G11`, `G1` |

## 8. Tests and Acceptance

| # | Criterion | Case / mutation |
|---|---|---|
| T1 | a value's death is read by every holder at once, and the value's count is untouched | `LeaseTest.EveryHolderOfOneCellSeesTheDeathAtOnce` (4 holders, `useCount() == 1`); `LeaseTest.GoneIsStatedBeforeTheOwnersMembersAreDestroyed` (the body rule); per-type: each watched value's own case |
| T1b | the announcement is one store on the destroying thread: no lock, no allocation | mutation: take a mutex or allocate in `announceDead()` → the case's lock-order/allocation counter fires; `P1`'s hang is the same witness from the other side |
| T2 | an entry ends at the walk that sees an empty lease, and a lookup before the walk rebuilds | `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` (a texture dropped and a new one allocated at its address: the fresh texel is uploaded and drawn; red with the lookup's lease arm removed) plus `ContentTheHostNoLongerHoldsLeavesResidencyBehind` (the walk); mutation: skip the lease check → the dead row is served |
| T3 | an upload ends with its buffer; a stale binding is cleared; a persistent instance buffer uploads once | the existing five-edit case, the not-redrawn `F4` case, and an instanced draw over N frames counting `stream_builds`; mutation: restore the host-share arm → the stale-revision row survives |
| T4 | the instance slice is not a geometry binding | landed (`B2`): `VkBuiltinProgramTest.TwoDrawsOfOneRevisionPlaceTheirOwnInstances` (two draws of one revision with different instance buffers, one frame - each lands where its own matrix places it; the mutation is a field on the entry, which would place the second with the first's), `VkResidencyTest.ReleasingAGeometryLeavesTheInstanceStreamToItsBuffer` (a geometry release keeps the command's upload) and `ReleasingAGeometryNamesTheInstanceSliceItsPrimitivesDeclare` (a primitive's slice, which the shape DOES own, leaves with it; red without that arm) |
| T5 | release builds nothing | landed (`B2`): `VkResidencyTest.AReleaseReadsTheCachedValueAndNeverDescribesTheContent` (a never-drawn geometry: `cachedDescription()` is null before AND after the release, so the read built nothing; then release-edited-then-release) and `AReleaseOfAnEditedShapeLeavesTheSupersededEntryToTheFrameEnd`; the mutation is `description()` in the verb - the null answer becomes a built value |
| T6 | two devices, one value, both ledgers reach zero | landed (`B3`): `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue` - two backends, the value dropped on a THIRD thread while both frame, both ledgers at zero with their retired counts moved, and both still drawing a fresh value; red on BOTH devices when an entry holds the value again |
| T7 | a holder may ask from another thread while the owner dies; no race | `LeaseTest.AHolderMayAskFromAnotherThreadWhileTheOwnerDies`, and the same under TSan (`VN_TSAN_TARGET=test_core`, verified 0 warnings) |
| T7b | a device torn down with live values leaves no entry naming a dead value | ASan/TSan teardown case (the cell is refcounted; the value's announcement reaches a cell nobody reads) |
| T8 | the superseded-shape promise stays exact | `ASupersededShape` re-pinned: the held packet keeps it, dropping it makes it collectable at that frame end |
| T9 | a frame head that describes revised content does not deadlock | a fullscreen program (or material) edited, then drawn: the head describes it under the cache lock; mutation: make the announcement call a sink that takes the cache lock → the case hangs |

## 9. Status and Evolution

### 9.1 Current Status

Draft, fourth revision. Three halves are **implemented and green**. `B0`: `detail::LeaseCell` is an atomic control block
with `announceAlive` / `announceDead` / `target`, `Lease::get()` reads it with acquire, `RenderEngine` calls the verbs,
and `test_core`'s `LeaseTest` (8 cases) passes in the normal tree and under ThreadSanitizer with 0 warnings. `B1a`:
`Buffer` owns a cell and mints `lease()` from it, `StreamEntry` holds a lease instead of a share, `hostHoldsLiveCopy` is
deleted, and `test_vk`'s suite is green - including the re-pinned instance-stream case and the recycled-address case,
which now passes through the LOOKUP's stale-row withdrawal rather than the sweep. `B1b`: `GeometryDescription`,
`ShaderProgramDescription` and `Texture` own a cell and mint `lease()`, their three entries hold the lease plus the scalars
they need (`ProgramEntry::program` is the `ContentRef` the pipelines are keyed by), `ProgramCensus` is deleted, and every
lookup validates the lease. `B3` closed the last half: the decision is an ADR, the threading page states the no-callback
rule, and `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue` proves two devices end their own entry for one
shared value. `test_vk` 304 cases green, TSan 0 warnings, the backend ABI moved to `10u` with the
gate's extractor widened (it could not see a field whose braced initialiser calls something). Three claims carry
the whole design: **the death path calls nothing** (`§2.7`; without it the design deadlocks), **every watched value is
leased, `Buffer` included** (`§2.3`; without it the stream pool is a per-frame re-upload or a cross-device leak), and
**the capability is the framework's `Lease`, not a new type** (`§2.2`, `D8`/`D15`/`D16`).

### 9.2 Known Gaps

- `P7` is measured (see the row): one `make_shared` per watched value, 7-8 ns, ~3 % of a mesh-sized `Buffer`'s
  construction - so the eager cell stays and the lazy variant is not built (Q2).
- A dead row is collected at the next walk, not at the instant of death (`P9`). Every reader of the numbers walks under
  the same lock, so the window is invisible to a host; it is one frame and equals today's timing. A LOOKUP before the
  walk is answered by the lease (`C8`), which is the witness `ARecycledTextureAddressDoesNotServeThePreviousPixels`.
- `F4`'s stale-binding clear is a deliberate one-case cost, not zero; a host that edits a buffer and never redraws
  still pays one entry copy at that frame end (`B2` implements it as `Impl::clearBindings`, the body `dropUploads`
  already used; `VkResidencyTest.AnEditNoFrameDrawsLeavesTheSupersededUploadBehindAtOnce` is the witness and goes red
  with the clear removed).
- `F5` (refused fill) and `F7` (whole-buffer upload) remain as recorded.
- `D3`'s identity plumbing would be needed for cross-device telemetry or a residency panel; the trigger is a host that
  must FIND entries by content identity, and it would also need a liveness query that is not the registry's global lock.

### 9.3 Compatibility and Migration

Four batches, one revertable commit each:

**B0 (done)** `detail::LeaseCell` becomes the atomic control block with `announceAlive` / `announceDead` / `target`;
`Lease::get()` reads with acquire; `RenderEngine` migrates to the verbs; `LeaseTest` gains the holder, ordering and
cross-thread cases (`T1`, `T1b`, `T7`); `test_core` 8/8 and TSan 0 warnings.

**B1a (done)** `Buffer` owns a cell and mints `lease()`; `StreamEntry` holds one lease per buffer kind instead of a
share (the variant keeps the two element types erased); `sourceIsStale()` answers "the buffer ended, or it moved past
this revision"; `sweepUnheldStreams` asks the reader count and the lease and `hostHoldsLiveCopy` is deleted; `ensureStream`
withdraws a stale row at the lookup, before filing the new key. Witnesses `T3` (`VkResidencyTest`),
`VkBuiltinProgramTest.AnInstanceStreamNamesItsBufferAndEndsWhenItDies` and `ARecycledAddressDoesNotInheritThePreviousInstanceBytes`;
`test_vk` green.

**B1b (done)** the three remaining values (`GeometryDescription`, `ShaderProgramDescription`, `Texture`) own a cell and
mint `lease()` (announce in the constructor, `announceDead()` as the destructor body's first statement); their entries
drop the share and keep the scalars they need (`GeometryEntry::source`, `ProgramEntry::source` + `ProgramEntry::program`,
the texture entry's `source` + `revision`); the geometry / program / texture walks ask the lease and `ProgramCensus` is
deleted; every lookup validates the lease (`C8`). `P7`/`Q2` measured on this machine: one cell costs 7-8 ns
(`make_shared` + announce + read), 2.9-3.4 % of a 48 KB `Buffer`'s construction and ~26 % of a 1 KB one - accepted, the
lazy variant is not built. The three layouts grew a member, so the backend ABI moved to `10u` (`BackendAbi.hpp`), and
the gate's extractor was widened: it read `T x_{ make() };` as a method, so a field with a calling initialiser had been
invisible to it since `Buffer`'s cell landed (`scripts/check_backend_abi.py`, `scripts/backend_abi_baseline.txt`).
Witnesses `T2` (`VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels`, red with the lookup arm off),
`T7b` (existing teardown cases), `T8` (`ASupersededShapeLeavesTheResidencyItReplaced`) and `T9`; `test_vk` green, TSan
0 warnings.

**B2 (done)** release by the cached value and the staleness clear. `Geometry` / `ShaderProgram` gained
`cachedDescription()` (`DescriptionCache::peek`, the spelling `MaterialValues` already has) and
`Device::releaseContent` reads it, so a release never builds a description and answers "nothing resident" for a revision
nobody has described; `sweepUnheldStreams` asks one question (the bytes' own `sourceIsStale`) and clears the bindings that
still name a stale upload copy-on-write before withdrawing it, so an edit no later frame draws leaves no `VkBuffer`
behind. Closed the two adjacent findings in the same function: `T97` (a primitive's own instance slice is the shape's, so
`releaseGeometry` names it) and `T99`'s threading half (one "any thread, including during a frame" sentence at
`RenderDevice` and `RenderEngine`, replacing "call between frames" on the three overloads). Witnesses `T4`/`T5` plus
`VkResidencyTest.AnEditNoFrameDrawsLeavesTheSupersededUploadBehindAtOnce`; `test_vk` 303 cases green, TSan 48/48 with 0
warnings, all gates green.

**B3** supersede `ADR-2026-11-09` and write the `Lease`-as-liveness ADR (`D8`/`D15`/`D16`); rewrite
`graphics-content-lifecycle.md` 2.5/2.9/2.10 + `F5`/`F26`, `vk-backend.md` 2.5/2.25, `graphics-threading.md` (the
no-callback rule); re-pin the two-device cases; backend ABI bump for the entry field and the four value layouts.

**B3 (done)** the decision is written and the rows that stated the retired rule are repaired: `ADR-2026-11-09` is
retired (git keeps it) and `ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` states the current fact with
`D8`/`D15`/`D16` priced as options; `graphics-threading.md` gains 2.22 + `C27` + `D15` + `T48` (a death is stated, never
called back - one release store in the destructor body, holders evict at their own boundary); `vk-backend.md` 2.5's
boundary and `D9`, and `graphics-architecture.md`'s "a backend table" bullet, now name the lease instead of the retired
holding rule, and the index's 2026-11-27 entry records which half of it survives. The witness is
`VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue` (`T6`), plus the `Lease` cases under TSan. No ABI bump was
needed here: the four value layouts and the entry fields moved at `B1a`/`B1b`, and this batch adds no field (`10u`
stands).

### 9.4 Questions to Settle

- **Q1** Does an entry hold `Lease<GeometryDescription>` (16 bytes, asks the value's identity as well) or a narrower
  handle that only answers "empty"? **Settled at `B1b`: the full lease.** The narrow one would be a second type for the
  same question (`G1`), and `P7`'s measurement shows the cell itself is 7-8 ns - shrinking the handle would save nothing.
- **Q2** Is the cell's eager allocation acceptable for `Buffer` (`P7`)? **Measured 2026-12-10 and accepted**: 7-8 ns per
  cell against 215-265 ns for a mesh-sized (48 KB) buffer's construction (~3 %) and 27 ns for a 1 KB one (~26 %). The
  population that pays it most is the small transient buffer, and even there the cell is a quarter of one allocation-free
  object's birth; the lazy variant inside `Lease` is not built until a host shows the number on its own profile.
- **Q3** Should `releaseContent(Geometry)` keep today's "evict the shared upload too" or adopt "drop only this
  geometry's bindings"? The first is a bigger hammer on shared arenas; the second changes an existing case (`C7`).
- **Q4** Should the stale clear run in the stream walk, or eagerly when a frame re-points the binding? **Settled at
  `B2`: the walk.** Eager re-pointing only happens on a draw, which is exactly the case that already re-resolves the
  binding (`bindingsCurrent`), so it would fix nothing for the geometry nobody draws again - the case the clear exists
  for. It costs one entry copy per geometry that named the stale upload, and only while an entry IS stale.
- **Q5** What is the ABI window? `B1` changes four value layouts and every entry; is one bump at `B1` cleaner than one
  at `B3`?
- **Q6** Does any table read its value AFTER creation? A revision-keyed entry may not keep the description, but a
  `StreamEntry` keeps its buffer by design, so the audit distinguishes the two - the first implementation task.

## 10. References

### 10.1 Code

- `src/base/core/sdk/vine/Lease.hpp` - `detail::LeaseCell` (`announceAlive`, `announceDead`, `target`, the atomic
  target), `Lease` (`get`, `operator bool`, the private mint, `friend T`): the capability this design adopts, and the
  thread contract it states.
- `tests/test_core/LeaseTest.cpp` - `EveryHolderOfOneCellSeesTheDeathAtOnce`,
  `GoneIsStatedBeforeTheOwnersMembersAreDestroyed`, `AHolderMayAskFromAnotherThreadWhileTheOwnerDies`, plus the four
  original cases.
- `src/viz/graphics/src/RenderEngine.cpp` - the in-tree owner: `lease_cell_ = make_shared<LeaseCell<RenderEngine>>()`
  then `announceAlive(this)` :45-46, `lease()` :55, `announceDead()` in `~RenderEngine` :86-88 (the body-placement
  precedent); `src/viz/graphics/sdk/vine/graphics/RenderEngine.hpp` :1237/:1340 (`self()`, `lease_cell_`).
- `src/viz/graphics/sdk/vine/graphics/{OutputRegistry,PassRegistry,SceneView,DiagnosticsHandle}.hpp` - the existing
  holders of `Lease<RenderEngine>`: what "many holders, one cell" already looks like in this tree.
- `src/plugins/gfx_backend_vk/src/internal/ContentCaches.cpp` - `ensureStream` :378, `withdrawStream` :424,
  `sweepUnheldStreams` :456, `hostHoldsLiveCopy` :484, `dropUploads` :505, `withdrawGeometry` :589,
  `sweepUnheldGeometries` :617, `sweepUnheldPrograms` :716, `ensureGeometry` :846, `bindingsCurrent` :923,
  `republish` :974, `fillStreams` :1026, `failGeometry` :1100, `releaseGeometry` :2344, `endFrame` :2539; the table
  keys :219/:221/:240/:244; `planCommand` :1505 (the material read at :1544), `planFullscreen` :1652 (the program read
  at :1660), the public verbs :2168.
- `src/plugins/gfx_backend_vk/src/internal/ContentImages.cpp` :694 (`releaseTexture`'s key), :729 (`sweepUnheldTextures`).
- `src/plugins/gfx_backend_vk/src/internal/Device.cpp` - `resolveFrameHead` :1949 (the cache lock held across the
  head), :1953/:1971 (the planning calls), `releaseContent(Object)` :4352 (the BUILD), the `MaterialValues` arm (drops
  nothing), :4367, :4375, :4389.
- `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/ContentCaches.hpp` - `StreamEntry`, `ChannelBinding`,
  `IndexBinding`, `GeometryEntry`, `ProgramEntry`, `Lock`, `FrameBuilds::borrow`.
- `src/base/core/sdk/vine/RefCounted.hpp` - `refs_`, `addRef`, `release`, the protected destructor: where the last
  reference is known, and where the third revision put the capability (rejected in `D8`).
- `src/base/core/sdk/vine/Buffer.hpp` - `class Buffer : public RefCounted<Buffer<T>>` :63, the members, `Edit`,
  `revision()`, `bytes()`.
- `src/viz/graphics/sdk/vine/graphics/DescriptionCache.hpp` - `get` :100 (the build and the cached-pointer assignment
  under the cache mutex), `peek` :122.
- `src/viz/graphics/sdk/vine/graphics/ContentId.hpp` - `ContentRef` :141, `contentRefOf` :182, the registry's `alive()`
  contract :203.
- `src/viz/graphics/sdk/vine/graphics/Geometry.hpp` (`GeometryDescription`, `revision()`, `setRevision`,
  `description()`), `ShaderProgram.hpp`, `Texture.hpp` (`Object` + `RefCounted`, not a value),
  `RetirementQueue.hpp` (`retire` :73), `Object.hpp` (the virtual destructor).

### 10.2 Documents and ADRs

- `.ai/research/graphics-2026-12-10-review-43-content-updates-and-residency-granularity.md` - the findings this design
  closes (`F1`–`F9`) and the industry/OSG survey.
- `.ai/research/graphics-2026-12-10-review-44-residency-design-critique.md` - the audit that moved the reclamation out
  of the destructor (`A3`), added `Buffer` as a watched value (`A5`), dropped `InstanceBinding`, and re-argued
  `D3`/`D4`; its §5.2 records this fourth revision.
- `.ai/design/graphics-content-lifecycle.md` 2.5, 2.9, 2.10, `F5`, `F26`; `.ai/design/vk-backend.md` 2.5, 2.25;
  `.ai/design/graphics-threading.md` (to gain the no-callback rule); `.ai/design/graphics-geometry.md` 2.5 (the
  two-level revision).
- Superseded by this design: the 2026-11-09 address-key ADR (retired with `B3`; the in-tree statement is
  `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`); kept as context:
  `ADR-2026-11-10-gpu-residency-pinned-by-content.md`, `ADR-2026-11-11-content-identity-is-a-handle.md`,
  `ADR-2026-11-15-device-is-a-pool-sessions-own-frames.md`,
  `ADR-2026-11-26-buffer-bytes-are-caller-managed.md`.

### 10.3 External Sources

Patterns only, not API quotes: Qt's `QPointer` / `QWeakPointer` (a lazily allocated control block with an atomic
strong/weak pair, validity polled on access - the same shape as `Lease`, one type per framework rather than one list per
object), Qt's `destroyed(QObject*)` signal (the notify path, a connection list, which is what `§2.7` and the callback
rule forbid), Unreal's RHI release queues, wgpu's per-submission `used_resources` and `triage_referenced`, D3D12
residency-manager handles, OSG's `Referenced` / `DeleteHandler` / `releaseGLObjects`, and
`std::enable_shared_from_this` - the shape considered for the capability and rejected in `D8` (it exists so a type can
reach *its own* ownership record, which is not the same as letting another object observe its end).
