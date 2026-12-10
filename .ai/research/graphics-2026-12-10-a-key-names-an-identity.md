# A key names an identity; a lease says it ended

> **Status**: draft, first revision. Design only - nothing in this page is implemented.
> **Last verified**: 2026-12-10; every code line cited was read at this tree state, and `B0`-`B3` of
> `graphics-2026-12-10-residency-lifetime-proposal.md` are landed.
> **Scope**: the *identity* half of the load-bearing tables in `gfx_backend_vk` (geometry, program, texture,
> build claims, the frame's resolution map), the placement rule of the liveness announcement, and the two names
> one word is currently doing in that module. It changes no rendering, no seam and no content ownership.
> **Sources**: `ContentId.hpp`, `Node.hpp`, `Geometry.hpp`/`.cpp`, `ShaderProgram.hpp`/`.cpp`, `Texture.hpp`/`.cpp`,
> `MaterialValues.hpp`/`.cpp`, `ContentCaches.hpp`/`.cpp`, `ContentImages.hpp`/`.cpp`, `ResidencyClaims.hpp`,
> `TargetTable.hpp`/`.cpp`, `Device.cpp`, `RenderEngine.cpp`, `Lease.hpp`.
> **Backlog**: `../backlog/graphics.md` `T104`, `T105` (this design answers both), `T102`.

## 1. Overview

### 1.1 Problem and Background

`B3` closed the *liveness* question: a cache entry no longer holds the value its key names, it holds a `Lease`, and
a frame end ends the entry whose lease is empty. What is left is the other half of the same sentence - **what the
key IS** - and there the tree answers the question twice.

The content half of the module names a value by `ContentRef{id, revision}`: the plan rows, the fact tables and the
snapshot all key by it (`graphics-architecture.md` 2.6), and `ADR-2026-11-11-content-identity-is-a-handle` made the
handle the identity of every content kind. The backend's three residency tables still key by **address**:

| Table | Key today | The value's own identity |
|---|---|---|
| `geometries` | `const GeometryDescription*` (`ContentCaches.cpp:221`) | the `NodeId` `Geometry` inherits from `Node`, plus `revision()` |
| `programs` | `{const ShaderProgramDescription*, variant bits}` (`:219`) | `ProgramId` on the description, plus `revision()` |
| `pipelines` | `ContentPipelineKey{ContentRef, ...}` (`:244`) | the same `ContentRef` |
| `ContentImages::entries` | `const Texture*` + a revision field (`ContentImages.cpp:694`) | nothing - `TextureTag` exists but no texture mints one |

Two keys for one identity are already a recorded defect (`T104`: the program table answers "which program revision"
by address while the pipeline table next to it answers by `ContentRef`). And the address key has a second cost: while
the key was also the identity, a *new* value at a recycled address made two identities share one key, so every lookup
had to re-establish which one it had:

- `ensureGeometry` withdraws a row whose address now belongs to a different description (`ContentCaches.cpp:888-893`);
- `ensureProgram` does the same, plus a `source.get() == description` test on the hit path (`:779-786`);
- `viewFor` compares the entry's leased texture against the caller's and its revision against the caller's
  (`ContentImages.cpp`).

Those are three spellings of one guard, and the guard exists only because the key is an address. `B1b`'s `C8` states
it as a rule ("a row is served only while it names the live shape its key is the address of") - which is an honest
statement of a defect, not a design.

**The identity is not missing.** `Geometry` is a `Node` (`Geometry.hpp:402`), so it is constructed with a
generation-checked `NodeId` (`Node.cpp:114`, `ContentRegistry::instance().allocate<NodeTag>()`), and the memory note
that settled this says exactly what to do: *"geometry's identity is the `NodeId` that `Geometry` inherits from `Node`
… **Do not invent a `GeometryId` for this**"* (`../memory/graphics.md`). `ShaderProgram` mints its `ProgramId` and its
description already carries it (`ShaderProgram.hpp:75`). Only `Texture` mints nothing.

**Two smaller defects in the same neighbourhood.** The announcement that makes a lease answer "gone" is the first
statement of a destructor body by the rule `Lease` states - but `~RenderEngine` announces *after* `teardown()`
(`RenderEngine.cpp:87`), under a comment that claims the opposite, so the framework's oldest lease owner does not
follow its own rule. And `TargetTable::Lease` (`TargetTable.hpp:156`) is a second type called `Lease` in the same
module with the *opposite* meaning: it is a frame's mutual-exclusion claim on a target, not a liveness handle.

### 1.2 Goals

- **`G1` / `G4`**: one answer per question. Identity is a `ContentRef`; liveness is the cell; a table's key never
  carries a lifetime duty.
- **`G11`**: the address-vs-identity guard class is *deleted*, not documented. A future table cannot inherit it.
- **`G6`**: one spelling across the four tables and one name per concept in the module (`Lease` means liveness).
- **`G10`**: no per-frame cost is added; the only new cost is one registry insert per `Texture` lifetime, measured
  once against the zero it costs today.

### 1.3 Non-goals

- Not a second identity: no `GeometryId` is minted (`../memory/graphics.md` settled this), and no id is added to
  `Buffer` (`base/core`, four tables' worth of argument already rejected in the `B3` ADR).
- Not the upload table's key: a `Buffer` names no identity, so `StreamKey{address, revision}` stays; the lease is what
  keeps the address honest (`vk-backend.md` 2.5).
- Not the residency ledger's shape (`Residency.hpp`) and not a residency panel (`G8`: no consumer).
- Not `T102` (a release walking the geometry table once per buffer) and not `T103` (whole-buffer upload): both are
  measured items with their own triggers.
- Not a callback, an observer list or an announcement mixin: `B3`'s ADR prices and rejects all three (`D15`/`D16`).
- Not a rename of `vn::Lease` - the SDK vocabulary is the right one; the target claim is the newcomer.

### 1.4 One-paragraph Conclusion

Give every residency table the key the content half already uses - `ContentRef{id, revision}` - and let the entry keep
only what it must bind plus the `Lease` that says when to let go. Geometry needs nothing minted (its `NodeId` is its
identity, and the description carries it); the program table needs only the id its description already has; the texture
mints one `TextureId`, the last content kind that cannot name itself. Then the guard every lookup carries today -
"is this row really the value I hold, or a predecessor at my address?" - has nothing left to guard, because a
generation-checked id cannot collide, and `C8` becomes "the key is the identity". The same sentence fixes the two
smaller things: the announcement moves to the first statement of `~RenderEngine`'s body and a gate keeps it there for
every future owner, and the target table's `Lease` becomes `Claims`, the word the concept actually is.

## 2. Design Points

### 2.1 A table's key names an identity; a lease says only whether it ended (`G1` / `G4` / `G14`)

- **What it is**: three content kinds name themselves and one does not. `Geometry` is a `Node` and already owns a
  `NodeId`; `ShaderProgram` mints a `ProgramId` and its description carries it; `Texture` will mint a `TextureId` (the
  `MaterialValues` pattern: allocate in the constructor, release in the destructor). A table keyed by such a value is
  keyed by `ContentRef{its id, its revision}`, and the entry keeps the `Lease` plus the handles it binds. A `Buffer`
  names no identity, so the upload table keeps `StreamKey{address, revision}` and its row's lease is what makes the
  address honest.
- **Why**: `G14` - "which value is this" and "does it still exist" are facts of different subjects, and `B0`-`B3` put
  the second one in the value's own cell. Leaving the first one in the address makes the key answer both, and an answer
  with two jobs drifts: it already did (`T104`, and the guard in 2.2). `G4` - a key that is a value's identity needs no
  unwritten convention such as "the row must not outlive the address".
- **Boundary**: the id says WHICH and never whether; the registry's `alive()` is never asked per entry (it takes the
  process-global lock and is documented "once per content object lifetime, never per frame"), the cell is. A table
  never derives liveness from an id.

#### 2.1.1 Which values name themselves, counted from the module's tables

| Value | Its identity today | Becomes | Cost of the change |
|---|---|---|---|
| `GeometryDescription` | `NodeId` of its `Geometry` + `revision()`, but neither is carried | carries `ContentRef` (built from `Geometry::id()`), exposed as `ref()` | one 12-byte member, passed by the description cache's builder; no registry work |
| `ShaderProgramDescription` | `ProgramId` + `revision()`, both already carried (`id()`, `revision()`) | `ref()` next to them (or the backend calls `contentRefOf(id(), revision())`) | none - the data is there |
| `Texture` | nothing (`TextureTag` unused) | mints `TextureId`; `ref()` = `contentRefOf(id(), revision())` | one registry insert + erase per texture lifetime |
| `Buffer` | `(address, revision)`, and the address is kept honest by the lease | unchanged | none |

`MaterialValues` is left alone: no backend table is keyed by a material (its values are packed per draw and
`Device::releaseContent`'s material arm drops nothing), so an id-keyed material table does not exist to convert.

### 2.2 The "is this row really my value?" guard is deleted, not kept (`G1` / `G11`)

- **What it is**: the three lookups lose their identity guard. `ensureGeometry` no longer withdraws a row whose
  address was recycled (`ContentCaches.cpp:888-893`); `ensureProgram` no longer withdraws a row whose description ended
  and no longer tests `source.get() == description` on the hit path (`:779-786`); `viewFor` no longer compares the
  entry's leased texture or its revision against the caller's (`ContentImages.cpp`). `C8`'s rule becomes the key
  itself: a `ContentRef` names one value of one object, forever, because the registry moves a slot's generation on
  release and retires it on wrap (`ContentId.hpp`, `ADR-2026-11-11`).
- **Why**: `G11` - a guard is a defect that has been made visible; deleting it is the *test* of the design. If a
  lookup still has to ask "is this really mine", some key is still an address. `G1` - the guard and the lease were two
  spellings of one question, and the lease is the one that survives a destroyed value.
- **Boundary**: what a lookup still validates is the *bytes*, never the identity: `bindingsCurrent` compares a
  channel's `Buffer` revision against the upload it reads, and that is the reader's view, not the entry's key.

### 2.3 A release names the value the object left, and its identity comes from that value (`G4`)

- **What it is**: `Device::releaseContent` keeps B2's shape - `cachedDescription()` (`DescriptionCache::peek`, never a
  build) and then the cached value's `ref()` as the key. `releaseContent(Buffer)` keeps its address key.
- **Why**: `G4` - the verb answers for what the object actually left, not for what it moved on to. With identity keys
  the tempting shortcut exists (compute `contentRefOf(object.id(), object.revision())` from the live object and never
  touch the description at all) and it is wrong: after an edit that no frame has described, the object's *live*
  revision has no entry, so the release would answer "nothing resident" while the superseded row sits right there -
  a silent skip, where `peek` names it. `D8` records the rejection.
- **Boundary**: the id does not make an undescribed revision resident: that release still answers "nothing resident"
  and the superseded row still ends at the frame end that describes the new revision (`vk-backend.md` `T30`).

### 2.4 The announcement has one placement rule, and a gate keeps it (`G10` / `G11`)

- **What it is**: two halves, both already practised by the four watched values and the `Texture` exception:
  - **a constructor announces on its LAST line** - after every refusal, so a constructor that throws never advertises
    an object no caller can name (`Texture.cpp:60-62` states it);
  - **a destructor announces as its FIRST statement** - before anything it owns is released, so a holder never reads
    "alive" over a half-destroyed object (`Lease.hpp`).
  `~RenderEngine` is the one owner that does not do the second (announce after `teardown()`); it moves to the top.
  `scripts/check_lease_announcement.py` reads the tree: every class with a `LeaseCell` member has one
  `announceAlive(this)` in a constructor body and `announceDead()` as the first statement of its destructor body.
- **Why**: `G11` - today the rule is a sentence in `Lease.hpp` that one of five owners simply does not follow, and
  nothing can see it. The repo closes a defect of a framework-owned rule by making the defect unexpressible and adding
  the gate that keeps it so (`check_vk_layout_literals.py` is the same shape for barriers). `G10` - the gate is
  text-level and costs nothing at run time.
- **Boundary**: the rule is about *placement*, not about automating the announcement. A base class and a member both
  make the promise depend on something a later edit can move (`D5`, `D16` of the `B3` ADR), so the three lines stay
  written out and the gate guards them.

### 2.5 One name per concept: a lease is liveness, a claim is exclusion (`G4` / `G6`)

- **What it is**: `TargetTable::Lease` becomes `TargetTable::Claims` (and `TargetTable::lease(driver)` becomes
  `claim(driver)`). It is a frame's set of exclusivity claims on targets, given back in its destructor - a lock with an
  owner, never a liveness handle. `vn::Lease` stays exactly as it is.
- **Why**: `G6` / `G4` - the module now contains two types called `Lease` with *opposite* semantics, and
  `graphics-threading.md`'s own sentence "a lease is not a lock (`C5`)" is a warning the reader only needs because the
  word was borrowed twice. The SDK owns `Lease` (`base/core`), six in-tree holders, and an ADR; the plugin-private
  claim is the one that should move.
- **Boundary**: the rename is plugin-internal (`internal/TargetTable.hpp`), so it is not an SDK or ABI change; the
  design page's 2.18 / `C5` and the `Device.cpp` call sites change with it.

### 2.6 Two lifetime dialects, one rule for choosing between them (`G10` / `G14`)

- **What it is**: the framework has two ways to ask "is it still there", and they are not competing implementations:
  - an object that mints a `LeaseCell` (`Buffer`, the three descriptions, `Texture`, `RenderEngine`) is asked through
    the cell - the control block is a member the object already pays for, and the question is answered without the
    object staying alive;
  - an object owned by `shared_ptr` (`Chain` in `appfw`, the park's doomed handles, `Signal`'s state) is asked with
    `weak_ptr` - the control block already exists, and adding a cell would be a second one.
  The rule is: **whoever already owns the control block answers**; a type that owns neither gets a cell only where a
  table is keyed by it today (`B3`'s four values), never "for symmetry".
- **Why**: `G10` / `G14` - a `weak_ptr` beside an intrusive object is a second counted object (`D8` of the `B3` ADR),
  and a cell beside a `shared_ptr` is a second control block. Stating the rule is what stops the next session from
  "unifying" `appfw::CommandManager`'s three `weak_ptr<Chain>` lists into leases, which would be a redesign of
  ownership for no question answered.
- **Boundary**: a `use_count()` probe is legitimate where the question is "may I destroy this now" (the retirement
  park, `Device.cpp:1241`), and it is never evidence of "nobody wants this" (that is the defect `B3` deleted).

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | The geometry table keys by `ContentRef` | `GeometryDescription` carries its geometry's `NodeId` + revision; the table and the frame's resolution map key by it | not started |
| F2 | The program table keys by `ContentRef` | `{ContentRef, variant bits}`; `ProgramEntry::program` merges into the key; `withdrawProgram` takes one ref | not started |
| F3 | The texture table keys by `ContentRef` | `Texture` mints a `TextureId`; the image entry keys by `{id, revision}` | not started |
| F4 | The build-claim table keys by `ContentRef` | `ResidencyClaims::Key` becomes `ContentRef`, so "who may build this identity" is asked of the same identity the table stores | not started |
| F5 | The identity guard at every lookup is deleted | no lookup compares a value against the row it found; `C8` is the key | not started |
| F6 | The announcement's placement is a rule with a gate | constructor last line / destructor first statement; `~RenderEngine` fixed; `check_lease_announcement.py` | not started |
| F7 | The target claim is named for its concept | `TargetTable::Claims` / `claim(driver)` | not started |
| F8 | The dialect rule is stated | §2.6, cited by the design pages it affects | not started |

### 3.1.1 F1 - F5 one identity, one key

- **Behaviour**: a table's key is the value the content half already names - `ContentRef` - except the upload table,
  whose value names nothing (`Buffer`). Every lookup is `find(key)` plus a failed-entry check; every sweep still asks
  only the lease; every release names the value the object has cached and reads its `ref()`.
- **Constraints** (`C1`, `C2`): a key is never a bare address; a lookup never compares a value's identity; a sweep
  never reads an id (the cell answers).
- **Requirements** (`R1`): no per-frame registry call; one registry insert/erase per `Texture` lifetime.
- **Acceptance** (`T1`-`T4`): a recycled address is a different identity and the table cannot answer the predecessor's
  row - the existing recycled-address cases re-pinned with "key by address" as the mutation; both devices still end
  their own entry (`T6` of the previous plan); the claim table answers per identity (`T3`).
- **Caveats** (`N1`): a `ContentRef` is 12 bytes on the value and a hash-keyed map over it is a different comparison
  cost than a pointer (a pointer is one load; a ref is two words + the id bits). It is not on any per-frame path that
  had a count: the tables are keyed once per resolved content per frame, which is the same operation the pipeline
  table already does with a `ContentRef` key.

### 3.1.2 F6 the announcement's placement

- **Behaviour**: as 2.4. `~RenderEngine` moves `announceDead()` above `teardown()`; the gate reads every class with a
  `LeaseCell` member and asserts the two placements.
- **Constraints** (`C4`): a constructor announces only when it did not throw; a destructor announces before releasing
  anything it owns.
- **Acceptance** (`T5`): `check_lease_announcement.py` runs as a ctest gate and reddens on `announceDead()` after a
  statement, and `LeaseTest.GoneIsStatedBeforeTheOwnersMembersAreDestroyed` remains the behavioural witness for the
  rule itself.
- **Caveats** (`N2`): the destructor ordering is observable only from another thread holding a lease - the same
  direction `Lease`'s `@warning` describes - so the gate is the only witness for a *misplaced* announcement.

### 3.1.3 F7 / F8 the name and the rule

- **Behaviour**: as 2.5 / 2.6. F8 emits no code: it is a paragraph in the pages that state the tables
  (`vk-backend.md` 2.5 / 2.25, `graphics-content-lifecycle.md` 2.5) plus a line in `.ai/memory/graphics.md`.
- **Acceptance** (`T6`): a `grep` of the corpus names no `TargetTable::Lease`; `check_cross_refs.py` stays green for
  the pages that change their section text.

## 4. Public Interface

| Where | What changes | What does NOT change |
|---|---|---|
| `GeometryDescription` (`graphics`) | a `ContentRef` member and `ref()`; the constructor takes the geometry's id | its channels / primitives / revision / `lease()`; `GeometryDescriptionPtr`; `DescriptionCache`'s "one per revision" |
| `Geometry` (`graphics`) | nothing - `id()` is `Node::id()` and the description cache passes it | every setter, `description()`, `cachedDescription()`, `bumpRevision()` |
| `ShaderProgramDescription` (`graphics`) | `ref()` (a one-line helper over `id()` + `revision()`) | its constructor, `id()`, `revision()`, `stages()`, `lease()` |
| `Texture` (`graphics`) | a `TextureId` member, `id()`, `ref()`; the constructor allocates, the destructor releases | its kinds, sizes, `revision()`, `setImage`, `lease()` |
| `ContentRegistry` (`graphics`) | nothing - `TextureTag` already exists | `allocate<Tag>()` / `release` / `alive()` |
| `TargetTable` (`gfx_backend_vk`, internal) | `Lease` -> `Claims`, `lease()` -> `claim()` | what it guarantees: one claim per target per frame, released by a destructor |
| `ResidencyClaims` (`gfx_backend_vk`, internal) | `Key = const void*` -> `ContentRef` | `admit` / `claim` / `forget` / its state machine |
| `GeometryEntry` / `ProgramEntry` / the image entry | the key moves into the map; `ProgramEntry::program` merges into it | what each entry binds and the `Lease` it holds |

No new public verb, and no public type is removed: `cachedDescription()` and `peek` stay (2.3, `D8`).

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

- **C1** A residency table's key is a `ContentRef` where its value names itself, or `(address, revision)` where it
  does not (`Buffer`). A bare address as "the identity" is not a key.
- **C2** A lookup returns a row without comparing the value's identity against it, and never derives liveness from
  the key; a sweep asks the lease and nothing else.
- **C3** The registry is asked once per content object lifetime (its own contract), never per resolved content per
  frame; `alive()` is never on a walk.
- **C4** A watched owner announces `alive` on its constructor's last line and `gone` as its destructor body's first
  statement (§2.4), and the gate reads the tree for it.
- **C5** `Lease` means liveness. A mutual-exclusion claim is a claim (`Claims`), and a lifetime that is a `shared_ptr`
  control block is asked with `weak_ptr`.

### 5.2 Requirements (R#)

- **R1** No frame path gains a lock, an allocation or a registry call.
- **R2** A `ContentRef` key must keep behaving like an opaque value: equality and ordering by id then revision, no
  field compared separately (`ContentId.hpp` states the pair).
- **R3** Every table that converts keeps its sweep and its withdrawal body exactly as `B1b`/`B2` left them.

### 5.3 Invariants (N#)

- **N1** A recycled address is a different identity: no row built for a destroyed value can be found by a new one,
  whatever the allocator does. (Worked by generation, not by a comparison.)
- **N2** A value's id never repeats while the process lives: a released slot's generation moves on and a wrapped
  generation retires the slot (`ContentId.hpp`).
- **N3** The `Lease` still answers "gone" for a value whose entry has not been swept yet - the window is one frame,
  unchanged from `B1b`.

## 6. Caveats and Traps

### 6.1 P1 Converting a table and leaving one lookup on the address

- How it fails: the table keys by `ContentRef`, one call site still looks up by pointer (a `find(&description)` that
  compiled because both are hashable differently), and that call silently misses - a resident row re-uploads every
  frame, or a release answers "nothing resident" forever.
- How to detect it: the steady-state case for that table (`stream_uploads` / `halves` / `texture_uploads` stays 0 on
  a warm frame) and a compile-visible key type - the map's key type must be the only way to look in.
- How to prevent it: change the map's key type, not the lookup's argument; let every old spelling fail to compile.

### 6.2 P2 Reading the release through the live object instead of the cached value

- How it fails: after an edit with no frame in between, a release computed from the object's *live* revision misses
  the superseded row and answers "nothing resident" - the host sees a release that did nothing.
- How to detect it: `VkResidencyTest.AReleaseOfAnEditedShapeLeavesTheSupersededEntryToTheFrameEnd` (`B2`) asserts the
  superseded row is what the release names.
- How to prevent it: keep `cachedDescription()` + `peek` in the verb (`D8`).

### 6.3 P3 Minting an id inside a constructor that can throw

- How it fails: `Texture`'s constructor throws on four refusals; an id allocated before them leaks a slot (and, worse,
  a generation) for a texture no caller can name.
- How to detect it: the registry's books (`ContentRegistry` counts live slots) drift after a refused construction.
- How to prevent it: allocate on the same last line that announces `alive`, after every throw (mirrors `Texture.cpp`
  today), and release in the destructor before announcing `gone`.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Invent a `GeometryId` and allocate it on `Geometry` | `Geometry` inherits its identity (`NodeId`); a second id for one object is two answers to one question, and `.ai/memory/graphics.md` already decided this. Two ids would also mean two registry slots per geometry | `G1`, `G14` |
| D2 | Key by the `LeaseCell`'s address | A cell dies with its value, so the address is recycled - the defect being fixed, spelled with the newer object | `G1` |
| D3 | Key by the registry's `alive()` | The query takes the process-global lock and is documented "never per frame", while a sweep runs per entry per frame | `G10` |
| D4 | Keep the address key and the guard, and document it | The guard is the only place that knows the key is not an identity; `B1b`'s `C8` had to be written as an exception because of it | `G11`, `G1` |
| D5 | Automate the announcement with a base or a member | Late (a base destructor runs after the derived members) or declaration-order dependent (a member works only if declared last) - priced in the `B3` ADR (`D16`) | `G11` |
| D6 | Unify `appfw`'s `weak_ptr` lists into leases | The control block already exists (`shared_ptr`-owned chains); a cell beside it is a second control block, and the ownership redesign buys nothing | `G10`, `G14` |
| D7 | Rename `vn::Lease` to something narrower | It is SDK vocabulary with six in-tree holders and the meaning the ADR states; the plugin-private claim is the newcomer and the one that should move | `G6`, `G4` |
| D8 | Delete `cachedDescription()` / `peek`, and have a release key off the live object's ref | A release would name the revision the object moved on to, silently skipping a resident superseded row (6.2) | `G4` |
| D9 | Give `Buffer` a content id so all four tables key alike | `Buffer` lives in `base/core`, has no content-domain tag, and its `(address, revision)` key is legitimate because the lease keeps the address honest; the cost is every `Buffer` in every module for one table's symmetry | `G14`, `G8` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
|---|---|---|
| T1 | a new value at a recycled address is a different identity | `VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels` and `VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes` re-pinned: the mutation becomes "key by address" instead of "skip the lease check" |
| T2 | two devices still end their own entry for one shared value | `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue` (`B3`), unchanged and green after the conversion |
| T3 | the build-claim table answers per identity, and a withdrawn claim does not resurrect a converted key | `ContentCaches`/`ResidencyClaims` cases plus a new case: two descriptions of one geometry revision name one claim key, a new revision a new one |
| T4 | a converted table's steady state still uploads/compiles nothing | `VkResidencyTest.TheSecondFrameOfTheSameContentBuildsNothing` for each converted table (`stream_uploads`, `halves`, `texture_uploads`) |
| T5 | the announcement's placement is a rule with a witness | `python3 scripts/check_lease_announcement.py` as a ctest gate, red with `announceDead()` moved below a statement; `LeaseTest.GoneIsStatedBeforeTheOwnersMembersAreDestroyed` stays the behavioural case |
| T6 | one name per concept | `grep -r 'TargetTable::Lease'` finds nothing; `check_cross_refs.py` green after 2.18 / `C5` change |
| T7 | no per-frame registry call | `VkResidencyTest`'s ledger and `ContentRegistryTest`; a debug counter on the registry's `alive()` stays 0 during a steady frame |

## 9. Status and Evolution

### 9.1 Current Status

Draft, first revision. Nothing implemented. `B0`-`B3` of the residency plan landed, which is what makes this design
possible: the lease removed the lifetime duty from the key, so what is left of the key is only "which value is this".

### 9.2 Known Gaps and Backlog

- `T102` (a release walking the geometry table once per buffer) and `T103` (whole-buffer upload) stay measured, not
  addressed here.
- A residency ledger row still names no identity (`ResidencyRow` has no id field). With F1-F3 landed the data is
  available; adding it is a ledger-shape change with no consumer today (`G8`, backlog `T30`'s panel trigger).
- The `T104` / `T105` rows are answered by this design and should be retired with the batch that lands F1-F2.

### 9.3 Compatibility and Migration

Four revertable batches; each is green on its own.

**B4 the announcement's rule.** `~RenderEngine` announces first; `scripts/check_lease_announcement.py` + its ctest
entry; the rule stated in `Lease.hpp`'s note and in `graphics-content-lifecycle.md` 2.10. No ABI change.

**B5 the geometry and program keys (F1, F2, F4, F5).** `GeometryDescription` carries `ContentRef`; `geometries`,
`FrameBuilds::resolved_` and `ResidencyClaims` key by it; `programs` keys by `{ContentRef, bits}` and
`ProgramEntry::program` merges into the key; the identity guards at both lookups are deleted. `GeometryDescription`'s
layout grows, so `VN_RENDER_BACKEND_ABI_VERSION` moves and the baseline line is appended.

**B6 the texture key (F3).** `Texture` mints `TextureId` on the constructor's last line and releases it first in the
destructor; the image entry keys by `ContentRef`; `viewFor`'s comparison is deleted. Another layout change and ABI
bump in the same line - or folded into B5 if the two land together, which the ABI gate would prefer.

**B7 the name (F7) and the rule (F8).** `TargetTable::Lease` -> `Claims`, `lease()` -> `claim()`, the design page's
2.18 / `C5` and the `Device.cpp` call sites; §2.6 written into `vk-backend.md` 2.5 and `.ai/memory/graphics.md`.

### 9.4 Questions to Settle

- **Q1** Should `ShaderProgramDescription::ref()` exist, or should the backend call `contentRefOf(id(), revision())`?
  The first is one spelling for three kinds (`G6`); the second adds no member to a value the ABI freezes.
- **Q2** Does `Texture` need the id, or is the address key + lease check (today, correct) worth keeping for one table
  to avoid a registry insert per texture? This design says yes to the id, for one spelling and because the guard it
  deletes is the last one of its class; it is the first half to drop if the batch must be smaller.
- **Q3** Is the announcement gate text-level enough to be worth a ctest entry, or should it live in
  `check_comment_blocks.py`? A separate script follows `check_vk_layout_literals.py`; folding it in would hide it.
- **Q4** Does `ResidencyClaims` need the conversion in the same batch as the tables? Its key is the same description,
  so leaving it on `const void*` would keep a second spelling of one identity for one batch.

## 10. References

### 10.1 Code

- `src/viz/graphics/sdk/vine/graphics/ContentId.hpp` - `Id<Tag>`, `ContentRef`, `contentRefOf`, `ContentRegistry`
  (`allocate<Tag>()` at :~250, `release`, `alive`), the generation rule.
- `src/viz/graphics/sdk/vine/graphics/Node.hpp` :83/:102 - `Node` and `id()`; `src/viz/graphics/src/Node.cpp` :114 -
  the allocation.
- `src/viz/graphics/sdk/vine/graphics/Geometry.hpp` :339 (description), :402 (`Geometry : public Node`), :828/:843
  (`description()` / `cachedDescription()`); `src/viz/graphics/src/Geometry.cpp` :35-52 (the description's constructor
  and destructor), `Geometry::~Geometry() = default`.
- `src/viz/graphics/sdk/vine/graphics/ShaderProgram.hpp` :52 ("IT NAMES ITSELF"), :75 (the constructor takes the id),
  :87 (`id()`), :110 (`id_`).
- `src/viz/graphics/sdk/vine/graphics/Texture.hpp` :46/:189/:235; `src/viz/graphics/src/Texture.cpp` :34-70 (the
  constructor's refusals and its last-line announcement, the destructor's first-line one).
- `src/viz/graphics/sdk/vine/graphics/MaterialValues.hpp` :253 / `src/viz/graphics/src/MaterialValues.cpp` :8 - the
  minting pattern this design reuses for `Texture`.
- `src/plugins/gfx_backend_vk/src/internal/ContentCaches.cpp` :219/:221/:240/:244 (the keys), :378 (`ensureStream`),
  :456 (`sweepUnheldStreams`), :637 (`sweepUnheldGeometries`), :738 (`sweepUnheldPrograms`), :779-786 (the program
  lookup's guard), :872-893 (the geometry lookup's guard), :1010 (`republish`), :1136 (`failGeometry`); the table
  declarations in `ContentCaches.hpp` :113/:182/:260/:394/:445.
- `src/plugins/gfx_backend_vk/src/internal/ContentImages.cpp` :694 / :906 (the texture key and the lease it files);
  `ContentImages.hpp` :135.
- `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/ResidencyClaims.hpp` :56-57 (`Key = const void*`),
  :184 (`admit`), :200 (`forget`).
- `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/TargetTable.hpp` :156 (`class Lease`), :182
  (`size()`), :591 in `TargetTable.cpp` (`lease(driver)`).
- `src/viz/graphics/src/RenderEngine.cpp` :84-100 (the destructor's order today), :293 (`teardown`).
- `src/base/core/sdk/vine/Lease.hpp` - `announceAlive` / `announceDead` / `target`, and the placement note.

### 10.2 Documents and ADRs

- `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` - the liveness half this one finishes.
- `../decisions/ADR-2026-11-11-content-identity-is-a-handle.md` - identity is a handle, the generation rule, and the
  tables that already moved.
- `../design/vk-backend.md` 2.5 / 2.18 / 2.25, `../design/graphics-content-lifecycle.md` 2.5 / 2.10,
  `../design/graphics-architecture.md` 2.6 (the four identity shapes, whose backend bullet now states the lease).
- `../research/graphics-2026-12-10-residency-lifetime-proposal.md` - `B0`-`B3`, the plan this one continues.
- `.ai/memory/graphics.md` - the note that settled "geometry's identity is its `NodeId`; do not invent a
  `GeometryId`", and the record of the content-half conversion.

### 10.3 External Sources

None needed: this page moves a fact to the home the repo already chose. The comparable shapes are Qt's
`QPointer` (a cell polled for liveness) versus `QWeakPointer` (a borrowed share) - the two dialects §2.6 states.
