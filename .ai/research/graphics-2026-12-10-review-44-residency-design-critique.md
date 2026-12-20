# Review 44: auditing the residency-lifetime design

> **Status**: audit record. Nothing in `src/` was changed. The design it audits is
> `graphics-2026-12-10-residency-lifetime-proposal.md` (revised by this pass).
> **Last verified**: 2026-12-10; every code line cited was read at this tree state.
> **Scope**: whether the proposal's mechanism is right - its decision frame, its concurrency, its per-subject choice, and
> whether it matches how graphics systems outside this repo solve the same problem.
> **Outcome**: one fatal defect (a lock order the design claimed not to have), one unsound binding, two rejected
> options argued against the wrong artifact, and one layering concession that the alternatives price out worse.

## 1. What Was Audited, And How

The proposal was read against the code it would change, not against its own summary: `ContentCaches` entries and
sweeps, `ContentImages`, `DescriptionCache`, the `Device` frame head and release verbs, `ContentId`, `Buffer`,
`RetirementQueue`. Four questions were asked of every design point:

1. **Is the mechanism forced, or is it one of several?** A design point that reads like a preference loses to a cheaper
   one the text did not consider.
2. **What lock is held where?** Every "nothing takes a lock on the frame path" claim was checked against the actual
   call site, including the calls that reach *content* from the backend.
3. **Is the subject of each field the thing it describes?** (`G14`)
4. **Does an outside system already solve this, and with what?** Not pattern-matching: the artifact, its cost and its
   failure mode.

## 2. The Decision Frame The Draft Was Missing

The draft listed eleven rejected options but never stated the partition they are drawn from, so a reviewer could not
tell whether an option was missing. There are exactly **three homes for the observation a cache needs**:

| Home | Shape | Cost | Why it loses (or wins) |
|---|---|---|---|
| **In the object** | one notice slot per value; the value announces its last release | one pointer per value, block on first subscribe | **chosen** - no registry, no second key, one event covers both "identity gone" and "revision superseded" |
| **In a side table** | registry keyed by address (proxy, count, group) | a process table, and a hole whenever an address is reused before the entry is cleared | `D1`/`D2`/`D12`: a second lifetime mechanism, plus an ordering invariant |
| **In the identity** | key by `(id, revision)`; ask the id whether it is alive | a key that outlives the object, and a liveness *query* | `D3`: the query is `ContentRegistry::alive()`, which takes the process-global registry lock and is documented "never per frame" |

The design also needed one sentence it did not have: **a counter cannot be repaired**, because the counter of a shared
value necessarily contains the cache's own shares, and subtracting them is arithmetic over entries the cache does not
own. That sentence is what makes the notice forced rather than preferred; it is now `§1.1` and `§2.1` of the design.

## 3. Findings

| # | Finding | `G#` | Disposition |
|---|---|---|---|
| A1 | The rejected-option list is enumerative, not a partition; the reason the counter cannot be fixed is absent, so `D1`-`D11` cannot be checked for completeness | `G1`, `G12` | fixed: `§1.1` frame, `§2.1` |
| A2 | `D4` argues against a weak reference that "cannot enumerate holders", which is false of the real artifacts (`shared_ptr` control block, Boost `intrusive_ptr_target`), and ignores that this repo already uses `shared_ptr` + `weak_ptr` for `StreamEntry` and the park | `G1`, `G6` | fixed: `D4` now argues home and cardinality |
| A3 | **Fatal as drafted.** `C6` (an entry keeps no share) lets the value's last release happen inside `DescriptionCache::get()`, under the content mutex - and the frame head calls `description()` while holding the device cache lock. A synchronous notice that takes the cache lock re-enters a non-recursive mutex on the same thread, and across threads the two locks form an ABBA pair | `G10`, `G11` | fixed: `§2.7` announce-then-drain, `C3`/`C4`, `P1`, `T9` |
| A4 | Reclaiming inside a destructor runs client work under a foreign, frame-length-contended lock; every outside system defers this | `G3`, `G10` | fixed by A3's split: announce synchronously, reclaim at the next lock acquisition |
| A5 | The stream arm's two substitutes are both defects: deleting it re-uploads every persistent instance buffer once per frame (`G10`), and `InstanceBinding` puts a draw argument on a revision-keyed entry (two draws of one revision may carry different buffers; a per-draw copy-on-write is an allocation on the recording path) | `G10`, `G14`, `R1` | fixed: `§2.3` `Buffer` announces, `§2.4` instance slice is not a binding, `D12`/`D13` |
| A6 | `D3` was rejected because "nothing needs identity", but the repo has `ContentRef`, a generation-checked registry, and a pipeline table already keyed by `ContentRef` while the program table is keyed by the description pointer - two keys for one identity. The real reason to reject it is `alive()`'s global lock | `G1`, `G10` | fixed: `D3`; the double key is backlog `T104` |
| A7 | The notice was priced as "a subscriber list plus lock" on a per-revision value, i.e. tens of bytes per description, without saying so | `G10` | fixed: lazy slot (`§2.2`, `P8`) - one pointer, block on first subscribe |
| A8 | `Texture` is `Object + RefCounted<Texture>`, not a "value type", so "the three values" mis-states the subject; the object-vs-revision difference was not justified | `G4`, `G14` | fixed: `§2.2`, `§4` |
| A9 | Death reaches every device, `releaseContent` reaches one; the asymmetry was unstated although it decides what a host may assume | `G4` | fixed: `C9` |
| A10 | "No superseded entry can exist" is true only after the drain, so a release after an edit is answered differently than the text implies | `G11` | fixed: `N5` |
| A11 | `T6` cannot fail for the reason it claims: a single-threaded two-device case proves fan-out, not the timing claim | `G11` | fixed: `T6` drops the value on a third thread |
| A12 | `N4`/`P4` understate the arm deletion: three behaviours change, not one | `G10` | fixed: `T3` names the per-frame re-upload explicitly |
| A13 | `§2.5` said the walk "decides nothing about content ... if it reads a value, the caller passed it", while the same paragraph's stale check reads `source->revision()` - a contradiction | `G4` | fixed: `§2.5` states that the walk reads only what the entry holds |

### 3.1 A3 in Full (the load-bearing one)

The chain, as it exists in the tree:

1. `Device::resolveFrameHead` takes `const ContentCaches::Lock cache_lock = owner.caches.lock()` for the whole head
   (`Device.cpp:1949`).
2. Inside it, `planFullscreen` reads `draw.program->description()` (`ContentCaches.cpp:1660`) and `planCommand` reads
   `command.material->description()` (`:1544`). The public verbs take `const Lock&` as the proof (`:2168`), so this is
   the documented, intended state.
3. `DescriptionCache::get` runs `build` **and assigns the cached pointer** inside its own critical section
   (`DescriptionCache.hpp:100`), so the old value's destructor can run there.
4. Under `C6` the cache is the last holder, so that destructor is the *last release* - and it runs on a thread that
   holds the device cache lock.
5. A notice that reclaimed in that callback would call `caches.lock()` on the same thread: a non-recursive `std::mutex`
   re-entered (deadlock/UB). Across two threads the host editing content holds the content mutex and waits for the
   cache; the frame head holds the cache and waits for the content mutex.

The fix is not "order the callbacks better"; it is that **the death callback must not enter the cache at all**. The
draft's own boundary sentence said the callback "uses only the dying value's address", which is necessary but not
sufficient. The revised design records the fact synchronously (token dead + atomic push) and reclaims at the cache's
next lock acquisition, where the lock is already owned; lookups validate the token, so correctness does not depend on
when the drain runs. `T9` is the witness, and its mutation (make the notice reclaim directly) hangs.

### 3.2 A5 in Full (why the instance slice cannot be a binding)

`command.instance_transforms` is a `BufferSlice<float>` on the `DrawItem`; two draws of the same geometry revision may
carry different transforms, and a host that animates them carries a new revision every frame. A field on the
revision-keyed `GeometryEntry` would therefore be (a) rewritten per draw by copy-on-write - an allocation on the path
`R1` says allocates nothing - and (b) wrong for the second draw. The instance upload's real keeper is the *buffer*, which
is exactly what `hostHoldsLiveCopy` was groping for, and exactly why the buffer has to announce.

## 4. Does It Match Industry Practice?

Yes, after the revision - and the draft was ahead in one respect and behind in another.

| System | How a resident resource ends | What this design takes |
|---|---|---|
| **OSG** | `Referenced` refcount; immediate destruction by default, `DeleteHandler` for opt-in deferral; per-context GL state is released by walking the scene at `releaseGLObjects(state)` | the *safe-point* reclamation (the draft's §2.1 claim that OSG "validates" synchronous notification was half true: OSG's default is immediate, but its context path is safe-point reclamation) |
| **wgpu** | `Arc`-counted resources in a `Hub` with generational ids; `triage_referenced` reclaims after submissions | the generation idea is present in this repo as `ContentId`, and `D3` prices its global lock honestly; the *deferral* is the same shape |
| **Unreal RHI** | refcounted `FRHIResource`; deferred deletion queued on the RHI command list and flushed at a safe point | announce-then-drain |
| **D3D12 / Vulkan** | no lifetime support at all: the engine must not free memory a submission can still read, so a park is mandatory | `RetirementQueue` already is that park; the design keeps it and only decides *when* to hand it work |
| **COM / `shared_ptr` / Boost `intrusive_ptr_target`** | the control block expresses "run this when the last strong ref dies" exactly | the event itself; the design declines the per-object pointer and pays it on four types instead |

The one thing this design does that the survey does *not* show is the **per-revision** subject: OSG and Unreal key GPU
state by an object, wgpu by a handle plus revision. Vine keys an entry by an immutable description *value* because a
frame in flight must draw the revision it recorded. That is the repo's existing two-level revision rule, not a new
invention - and it is why the notice sits on the description rather than on the geometry.

## 5. What Changed In The Design

- `§2.7` rewritten: announce synchronously, reclaim at the next lock acquisition, validate the token on lookup.
- `§2.3` rewritten: `Buffer` announces; no refcount decision remains in the module.
- `§2.4`/`F4`/`D13`: the instance slice is not a geometry binding.
- `§2.5`/`F3`: the stream walk is a staleness check, not a holder count.
- `D3`/`D4` re-argued; `D12`/`D13` added; `C3`/`C4`/`C5`/`C9`/`C10`, `N2`/`N3`, `P1`/`P9`, `T1`-`T4`/`T6`/`T9` updated.
- `§9.2` now prices the per-object pointer and the walk's timing; `§9.4` asks the questions that remain.

### 5.1 Third revision (same day): no callback at all, and the capability in the counter

A3 was fixed in the second revision with a retire queue: announce synchronously, reclaim at the next lock acquisition.
That is correct but it still **calls** something from a destructor, which the repo's callback rule forbids and which can
cascade through one destructor chain (`~GeometryDescription` destroys several `Buffer`s). The third revision deletes the
call:

- **Death records.** `RefCounted` gains `watch(intrusive_ptr<Token>)` and one lazily allocated block pointer. The last release
  sets every token's `dead` flag, frees the block, and calls nothing - so the ABBA question, the queue, the `weak_ptr`
  and the discard-on-teardown trap all disappear (`D14` records the rejected shape).
- **Reclamation is the walk that already exists.** The four frame-end walks ask `token->isDead()` instead of reading a
  refcount; every lookup validates the token too, so a row that is dead but not yet collected is never served (`P9`).
- **Where the capability lives** was the open placement question, and `RefCounted` won over a separate `Watchable` base
  and over a `RefCounted<D, true>` policy parameter (`D8`): the fact belongs to the counter (`G14`), every type already
  shares it (`G6`), and the block is lazy - an unwatched value pays one null pointer, allocates nothing, and touches no
  code. The cost is 8 bytes on 26 types for four consumers, paid once and priced in `P7`.
- **The destructor order stops being a rule** (`§2.8` of the design): the flags are set when the derived members are
  already gone, and because the act reads no member the position cannot make it wrong - which is the property a
  "member declared last" convention cannot offer.

### 5.2 Fourth revision (same day): the capability is the framework's `Lease`

The third revision's `Watchable` was a second counted object beside `intrusive_ptr` - its own count, own header, own
ADL friends - and a verb on `RefCounted` paid a pointer on 26 types to serve four. Both objections are answered by a
type the tree already has: `vn::Lease<T>` / `detail::LeaseCell<T>` (`base/core/sdk/vine/Lease.hpp`), minted by
`RenderEngine` and held by `OutputRegistry`, `PassRegistry`, `SceneView` and `DiagnosticsHandle`.

- **One cell, N holders, no list.** A lease is a handle over the owner's cell, so the death is one release store
  however many hold it; there is no registration and no unregistration, and an entry that ends for a non-death reason
  (a new revision, an eviction, a device reset) drops its handle instead of unregistering - which is the failure mode
  that made a `vector<shared_ptr<Token>>` or a lock-free stack unattractive (`D15`).
- **The cell was not read-safe across threads** - the one real gap. Its target is now `std::atomic<T*>`, written by
  `announceAlive` / `announceDead` (release) and read by `target()` (acquire), because the residency sweep asks from
  the frame thread while the app thread destroys. Implemented; `LeaseTest.AHolderMayAskFromAnotherThreadWhileTheOwnerDies`
  is the witness and `test_core` runs with 0 ThreadSanitizer warnings.
- **The announcement is placed, not inherited** (`D16`): it is the first statement of the owner's destructor body,
  because a base destructor runs after the derived members and a "member declared last" convention is exactly what
  `§2.8` exists to avoid. `RenderEngine` is the in-tree precedent.
- **`D8` reversed**: the verb-on-the-counter shape is rejected (26 types for four consumers, and a second count that
  duplicates `intrusive_ptr`). The third revision's "the position cannot make it wrong" argument is replaced by "the
  holder must not use a non-null answer without quiescence" (`P8`), which is the contract `Lease` already states.

## 6. What Is Still Open

The design's `§9.4` `Q1`-`Q6`. The one that decides the acceptance is `Q1` (is one pointer on every reference-counted
value acceptable, given that the block is lazy and the alternatives are a per-frame re-upload, a per-device count, or a
global-lock liveness query), with `Q3` (does `releaseContent(Geometry)` keep today's shared-arena eviction) as the
behavioural one. Everything else is naming, placement and ABI timing.

Independent of the design, review 43's `T97`-`T103` stay open, and this pass adds `T104` (two keys for one program
identity: `programs` by description pointer, `pipelines` by `ContentRef`) and `T105` (`GeometryDescription` carries no
id while `ShaderProgramDescription` does, so a table cannot name a geometry revision except by address). `B0` (the
framework half: atomic cell, owner-side verbs, `RenderEngine`, `LeaseTest`) is done; nothing in the backend has changed.

## 7. Gates

Run after the edits: `python3 scripts/check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`,
`check_doc_symbols.py`, `check_public_docs.py`. `B0` was built (`test_core`, `test_graphics`), tested (8/8 lease cases)
and run under ThreadSanitizer (0 warnings).
