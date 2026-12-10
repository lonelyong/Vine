# Review 43 — geometry/buffer updates and the granularity of residency, walked transition by transition

Dated: 2026-12-10. Non-authoritative: this page records the review and the backlog rows it justifies
(`T97`–`T103`); the normative text is the design page, header or gate each finding cites.

Scope: the five transitions a dynamic scene makes to a geometry — a **geometry revision** moves, a **buffer
revision** moves, a geometry's **buffer is replaced**, a geometry's **buffer is removed**, a buffer is
**destroyed** — plus the **granularity** of the two halves these transitions drive: what is re-uploaded /
rebuilt (update), and what is let go and when (reclamation). Read at `src/viz/graphics/sdk` (the identity and
announcement rules), `src/viz/graphics/src` (the collect/publish side), `src/plugins/gfx_backend_vk` (the
tables) and `tests/test_vk` (what is pinned). Review 21 (`Z25`–`Z28`, the sweep that ends an entry) and `T74`
(the shared upload table) are read first; nothing they closed is re-reported. Not in scope: rendering
correctness, threading races not caused by a release, and `vsg`.

Verified: working tree clean on `dev`; the code below was read at the line numbers cited (`git log --oneline -1`
was `f1e3c1a`+ at read time; `check_*` gates green after this page, §6). No build or `ctest` run: this round
changed no code.

**In one line**: the update path is sound and its unit is the right one (one upload per `(Buffer, revision)`,
one fact row per `GeometryDescription`); the reclamation path is sound for ONE device and has four defects or
precisions at its edges — a release that forgets instance streams (`F2`), a sweep probe that counts another
device's entry (`F1`), a release that builds a description (`F3`), and a stale binding that counts as a reader
(`F4`) — plus two stated costs (`F6`, `F7`) and three sentences that no longer match the code (`F8`).

## 1. The five transitions, and what "granularity" is being asked about

The question is not "does it draw the right pixels"; it is **which identity moved, which cache is keyed by it,
and what is the cost of that key moving**. Two identities exist, one announcement for each:

| Identity | Moved by | Consumers keyed by it |
|---|---|---|
| `Buffer<T>::revision()` | the `Buffer::Edit` scope's end (once per scope), or `setRevision`/`bumpRevision` for a write made outside the object (`Buffer.hpp:169-198`, `:353-372`) | the one upload table, `StreamKey = (Buffer address, revision)` (`StreamKey.hpp:36-52`), and the local-bounds cache (`Geometry.cpp:496-525`) |
| `Geometry::revision()` | `Geometry::setRevision` / `bumpRevision` only (`Geometry.cpp:445-457`) | `GeometryDescription` (one value per revision, `DescriptionCache.hpp:64-78`), the backend's geometry table keyed by that value's ADDRESS (`ContentCaches.hpp:227-239`) |

A transition is then read as: does it move one of these, and which table learns it. The answer, verified line by
line, is §2. The granularity question splits: **update** = what is copied/rebuilt when a key moves; **reclaim** =
what is released, by which trigger, and whether the released bytes can be named again.

## 2. The machine as built — transition → announcement → rebuild → end → cost

| Transition | What moves | What the backend does | What ends, and when | Cost |
|---|---|---|---|---|
| bytes edited in place | `Buffer::revision` (Edit scope) | next frame head: `bindingsCurrent` sees a new key, `republish` copies the geometry entry and fills only the moved stream (`ContentCaches.cpp:846-860`, `:923-986`, `:1026-1092`) | the previous revision's upload, at that frame's end: its reader was re-pointed and `hostHoldsLiveCopy` sees a revision mismatch (`:456-489`) | one WHOLE-buffer upload per revision (no dirty range); one entry copy per changed geometry per drawn frame |
| geometry revision | `Geometry::revision` | the geometry's next `description()` builds a new value at a new address (`Geometry.cpp:421-441`); the table admits a new key and `fillStreams` resolves it; buffers that did not move are FOUND in the stream table, not re-uploaded (`ensureStream`, `:378-423`) | the superseded entry, at the first frame end whose probe finds no outside holder (`sweepUnheldGeometries`, `:617-640`) | one description allocation + one entry per revision; uploads only for buffers whose identity moved (witness `StreamSharingTest.AShapeEditPaysOnlyForTheBufferThatChanged`) |
| a geometry's buffer replaced | nothing until the caller reports (`addBuffer`/`setPositions` announce the content epoch only: `Geometry.cpp:148-168`) | until `bumpRevision`, the description still names the OLD buffer and that is what is drawn; after it, the new value names the new buffer, so a new key and one upload (the old buffer's bytes stay, because the host's own `Buffer` share pins them) | the old entry at a frame end; the old upload only when the host also drops the old `Buffer` (the FPS readout's pattern, `FpsOverlay.cpp:249-251`) | one upload for the new buffer's bytes; the old buffer+upload stay resident while the host holds either the buffer or the stale description |
| a geometry's buffer removed | same: `removeBuffer` announces the epoch, `revision` is the caller's (`Geometry.hpp:409-417`) | after a revision, the new description has one channel fewer, so the slot shape, the vertex layout (pipeline key) and the entry are built again; without a revision the picture is unchanged although the graph re-collected | the old entry at a frame end; the old upload when no host holds it | one description + one entry; the removed buffer's upload stays while the host holds it |
| a buffer destroyed | nothing (the object is the announcement's subject while it lives) | impossible to do while a description or an upload still names it: both hold an `intrusive_ptr`, so the last reference goes when the entry ends (`ContentCaches.hpp:150-190`) | the upload at a frame end (or on `releaseContent(Buffer)`); its `VkBuffer` parks, and the `Buffer` object is freed with the entry's share | one park entry; the bytes go with the object |

Two facts make this coherence possible and are worth stating because both are load-bearing:

- **An entry holds the identity its key is** (`N11`, `vk-backend.md` 2.5, `:726-740`): the entry holds the
  description, which holds the channels' and primitives' `intrusive_ptr`s, which is why an address can never be
  recycled under a live key and why a destroyed geometry's buffers are freed only after its entry ends.
- **The bytes are one table, not one per reader** (`T74`): `StreamKey` is `(buffer, revision)`, so a channel, a
  primitive's indices and an instance stream are three READERS of one upload (`ContentCaches.hpp:150-212`,
  `vk-backend.md` 2.5 `:127-134`).

## 3. What holds (verified, with the witness or the line that makes it so)

- **Not drawing is not releasing, and that is on purpose**: hiding/culling moves no revision, so the geometry
  still holds its description, the entry stays and coming back retransmits nothing (`graphics-content-lifecycle.md`
  2.9/2.10, `VkResidencyTest`'s F27/F28 cases).
- **A dropped object ends at a frame end, in the right order**: geometries before streams, so the upload whose
  only reader was the withdrawn entry leaves in the SAME frame end (`ContentCaches.cpp:2539-2566`;
  `VkResidencyTest.ContentTheHostNoLongerHoldsLeavesResidencyBehind`).
- **A frame still recording keeps what it resolved**: the entry is borrowed, and the withdrawal/replacement order
  drops the table's share first and the recording frame's share last (`FrameBuilds::borrow`,
  `ContentCaches.hpp:295-330`; `VkMultiSessionTest.AFrameEndBesideARecordingDriverKeepsTheContentThatDriverNames`).
- **A superseded revision leaves without a host verb** (`Z25`'s fix; `VkResidencyTest.ASupersededShapeLeavesTheResidencyItReplaced`).
- **A byte edit needs no shape announcement and still draws the new bytes**: `Buffer::Edit` is the one
  announcement, and the box cache is refreshed per collection by `refreshBoxes`, which asks each leaf for its own
  key (`DrawListBake.cpp:413-455`, `ScenePublisher.cpp:255-262`). `ResidenceWireTest.AVertexBufferThatAnnouncesANewRevisionIsUploadedAgain`
  pins the pixels; the box half is pinned by the key itself (`Geometry.cpp:496-525`).
- **An edit pays for one upload, not one per revision** (the instance case):
  `StreamSharingTest.AnInstanceBufferEditedEveryFrameLeavesOneUpload` asserts `live == 4` and constant bytes over
  five edits.
- **An arena is uploaded once and bound at each segment's offset** (`StreamSharingTest.AnArenaSlicesOneUpload`,
  `TwoGeometriesReadingOneBufferShareOneUpload`); the slice is the reader's, never part of the key (`StreamKey.hpp:24-35`).
- **`releaseContent(Buffer)` leaves the geometry intact and marks exactly the bindings that named the bytes as
  holes**, so the next frame uploads exactly what left (`VkResidencyTest.ReleasingOneBufferLowersOnlyTheStreamsThatReadIt`).

## 4. Findings

| # | Severity | Finding | Evidence | Cites | Disposition |
|---|---|---|---|---|---|
| F1 | P1 (SDK) | **The holder probe cannot subtract another device's entry.** All four sweeps ask "is the value's share count one / is it no larger than my own entries". A second `RenderDevice` that drew the same content holds its OWN entry for the same description / program description / `Texture`, so after the host drops the object each device sees `useCount() == 2` and NEITHER ends its entry — and the entry holds the description, which holds the host's buffers. There is no host verb left either: `releaseContent` needs the object. | `ContentCaches.cpp:630-633` (`useCount() <= 1U`), `:733-741` (`shares > entries`), `:462-466` + `:484-489` (a second device's `StreamEntry` holds the same `Buffer`), `ContentImages.cpp:741`; one backend per window: `SurfaceWindow.cpp:486-503`, `RenderControl.cpp:56`; the SDK states two engines may describe one geometry: `Geometry.hpp:791-799` | `G1`/`G10` (the probe asks one cache's question of a shared object); `N11`'s rule needs a counted handle | fix needs a design point + ADR (the key's hold becomes a handle whose count a sweep can read); backlog `T98` |
| F2 | P1 (SDK) | **`releaseContent(Geometry)` frees vertex and index uploads but not instance-transform uploads.** `releaseGeometry` drops `description->channels()` and each `primitive.indices`, never `primitive.instance_transforms`. After the entry is withdrawn the geometry's own cached description still names that buffer, so `hostHoldsLiveCopy` keeps the upload for as long as the host keeps the geometry — which is exactly the host a residency-only release exists for. | `ContentCaches.cpp:2358-2377` (the loop) vs `Primitive.hpp:75-77` (`instance_transforms`); the code comment at `:2355-2357` and `vk-backend.md:143` both say "every buffer its shape reads"; the probe `:484-489` | `G4` (the verb's stated meaning), `G6` (contract in two places) | fix now: drop the instance slice's buffer too, with a case; backlog `T97` |
| F3 | P2 (doc+API) | **`releaseContent(Geometry)` builds a description to find its own key.** `Device::releaseContent` calls `Geometry::description()`, whose cache BUILDS on a revision miss — an allocation plus a read of `attributes_`/`primitives_` — although the release needs only the value the geometry already cached. Under the engine's "ANY THREAD, INCLUDING DURING A FRAME" that read can run beside a content edit; the device layer says the opposite ("call between frames, on the frame thread"). It also drops the cached superseded description without being able to release that revision (which then waits for a frame end), while answering `true`. | `Device.cpp:4364-4372`; `DescriptionCache.hpp:64-78`; `Geometry.cpp:421-441`; `RenderEngine.hpp:1027-1041`; `RenderDevice.hpp:398-412`; the current-revision limit is stated at `ContentCaches.cpp:603-612` | `G3`/`G4` (one call, one meaning), `G11` (a read that can race) | `peek()` instead of `get()` (never builds), and one threading sentence at both layers; backlog `T99` |
| F4 | P3 (accounting) | **A stale binding still counts as a reader.** The stream sweep keeps an upload while ANY `ChannelBinding`/`IndexBinding` holds it, even when that binding names a revision the buffer has moved past. The entry is only re-pointed when the geometry is next DRAWN (`bindingsCurrent` runs there), so an edited-then-not-redrawn geometry keeps its superseded upload — the residency row counts bytes no draw can ever use, and they free only at the next draw (the binding's share waits on the park's probe). | `ContentCaches.cpp:456-467`; the question the sweep does not ask is `bindingsCurrent` at `:923-970` | `G10` (a cost that is only true while hidden), `G11` (a number that reads as resident) | sweep-side precision: clear the stale binding (copy-on-write, `dropUploads`'s shape) when `bindingsCurrent` is false; backlog `T100` |
| F5 | P2 (robustness) | **A refused fill poisons the geometry's revision.** One upload failure (memory pressure is the real cause) makes `failGeometry` replace the working entry with a shaped FAILED one; every later frame answers null without retrying, and the claim is withdrawn each time. The only recovery is `releaseContent(Geometry)` — the test that proves recovery does exactly that, so the framework knows the workaround but does not state it to the host. | `ContentCaches.cpp:1092-1119` (`failGeometry`), `:858-870` (the `failed` shortcut), `:846-856` (a `failed` entry is not `Use`); recovery witness `ResidenceWireTest.ARefusedBuildIsWithdrawnInsteadOfPublished` | `G11` (a failure must be locatable and retryable), `G8` (no new mechanism: remember the CAUSE beside the refusal) | remember the cause; retry a memory-caused refusal when the pool's free bytes moved; name the recovery verb in the message; backlog `T101` |
| F6 | P2 (cost) | **Releasing one geometry walks the geometry table once per channel and once per primitive, copying every sharer's entry each time.** `dropUploads` re-points bindings by REPLACING each affected `GeometryEntry` (an allocation + a vector copy) — a semantically needed copy — but `releaseGeometry` runs it for each channel and each primitive of the released shape, so the released entry itself is copied up to `C+P` times and a shared arena re-publishes every sharer once per buffer. | `ContentCaches.cpp:505-545` (the copy), `:2344-2382` (the per-buffer loop) | `G10` (a release is not free; the unit of the walk is one buffer, the unit of the call should be one release) | one table walk per release (collect the buffers first); backlog `T102` |
| F7 | Note (cost) | **Update granularity is the whole buffer, and the entry is whole-copied per changed buffer per drawn frame.** `StreamKey` has no range, so editing one vertex re-uploads the buffer, and `republish` allocates a new entry even when one binding moved — deliberate (an entry is immutable because another driver may be recording from it), but a per-frame animated mesh pays a buffer upload + an entry allocation per frame. | `ContentCaches.hpp:150-190`; `ContentCaches.cpp:974-986`; `Buffer.hpp:12-60` (one announcement per scope, no ranges) | `G10` (the price of the immutability that makes the borrow rule work) | recorded, no fix until measured on real hardware; `T103` (dirty ranges) |
| F8 | P2 (doc) | **Three sentences no longer match the code.** (a) `setInstanceTransforms` says a stream whose report is missing "is uploaded again on every frame"; with the shared table the same `(buffer, revision)` is ONE upload — what a missing report actually leaves is a stale upload pinned by the old primitive (F4) and a whole table rebuild per edit. (b) `hostHoldsLiveCopy` says "the HOST still names" the bytes; the share it counts is often the CACHE's own description (the entry holds the primitive's slice), so the probe means "any outside holder of the live revision". (c) `RenderDevice::releaseContent` says "call between frames, on the frame thread" while the engine layer above it says "ANY THREAD, INCLUDING DURING A FRAME" and the device's own note says release verbs do not take the gate. | `Geometry.hpp:680-693`; `ContentCaches.cpp:466-489`; `RenderDevice.hpp:410` vs `RenderEngine.hpp:1030` vs `Device.hpp:68`; `Geometry.cpp:421-441` (the description DOES name the instance slice) | `G4`/`G6` (a stated cost that is not the cost; one rule, two spellings) | doc edit in whichever batch touches these files |
| F9 | Note (trap) | **`removeBuffer` does not remove the attribute from the drawn shape until `bumpRevision`.** It announces the CONTENT epoch, so the scene re-collects — but the collected row carries the geometry's cached description, which still names the channel, so the picture and the vertex layout are unchanged and the work is wasted. That is the "one announcement per batch, the caller reports it" law, but the member's name promises the change. | `Geometry.hpp:409-417`; `Geometry.cpp:170-174`, `:421-441`; `bindingsCurrent`'s shape-mismatch branch `ContentCaches.cpp:929-934` | `G4` (a name a caller may read as a completed action) | one sentence on `removeBuffer` ("the drawn shape changes at the next revision"); test gap (F9 is untested) |

## 5. What the caller must do (the table the audit exists to produce)

| The host changed | It must announce | If it forgets |
|---|---|---|
| bytes in place (same buffer, same length) | `Buffer::Edit` scope (or `setRevision` for a write made elsewhere) | the FIRST bytes are drawn forever, silently |
| bytes by growing/appending | the same `Edit` scope, between frames (a growth moves the storage; `Buffer.hpp:455-462`) | the upload's element count stays what it was |
| a channel's buffer, slice, or stride | `addBuffer`/`setPositions`/…, then `Geometry::setRevision` | the OLD buffer/slice is drawn (safe — it is still held), no report |
| a channel added/removed | the setter, then `setRevision` | the drawn shape is unchanged (F9) |
| a primitive's index span / topology | `setPrimitive`, then `setRevision` | the old span/topology is drawn |
| a primitive's material / program | the setter only (values travel with the row) | nothing — values are re-read per publication |
| instance transforms / count | the setter only (draw arguments, no revision) | the picture stays right; one superseded upload stays pinned (F4, F8a) |
| a node's transform/visibility | the transform/visibility setter | culling and commands stay where they were |
| "keep the object, free the GPU copy" | `releaseContent(Geometry)` / `(Buffer)` — and instance uploads today need the `(Buffer)` overload (F2) | residency stays until a frame end finds no holder |
| "this document is closed" | drop the last reference | residency ends at a frame end — on ONE device (F1) |

## 6. Test gaps (each is a case this audit could not find)

- `Geometry::removeBuffer` has no case anywhere in `tests` (F9's trap is unobserved).
- Releasing a geometry whose PRIMITIVE carries an instance stream (F2): the existing instance case
  (`StreamSharingTest:413`) puts the slice on the `DrawItem`, not on the `Primitive`, so the description never
  names that buffer and the omission cannot be seen.
- Two `RenderDevice`s drawing one `Geometry` (F1): needs a second backend instance in one test; nothing in the
  suite creates two devices.
- A byte edit followed by a frame that does NOT draw the geometry (F4): every existing residency case draws
  again before reading the row.
- A buffer replacement WITHOUT `bumpRevision` (the "stale picture is safe, nothing is reported" half of the
  table in §5) — the law is documented in `Geometry.hpp` and refuted by no witness.

## 7. Backlog rows added (see `../backlog/graphics.md`)

`T97` (fix now, SDK promise: instance streams in a geometry release) · `T98` (the cross-device probe) ·
`T99` (`peek` on release, one threading sentence) · `T100` (stale binding in the stream sweep) ·
`T101` (a refused fill remembers its cause) · `T102` (one walk per release) · `T103` (dirty ranges).

## 8. Gates

Documentation-only round: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`,
`check_doc_symbols.py`, `check_public_docs.py`. No build, no sanitizer, no `ctest` — no source line was touched.

## 9. Amendment 2026-12-10 — `intrusive_ptr` has no weak reference, and the fix does not need one

> **Superseded as the primary shape (2026-12-10)**: `graphics-2026-12-10-residency-lifetime-proposal.md` closes the
> same findings with a death ANNOUNCEMENT (no group, no counter, no registry) and supersedes `N11` /
> `ADR-2026-11-09`; the group discussion of §9.3-§9.4 here remains the cost comparison and the fallback if a notice on
> an SDK value is judged too invasive.

`RefCounted<T>` offers no weak reference, so "who else names this address" cannot be asked OF the object, and an
address-keyed side table cannot hold a non-owning pointer to a live value without risking a dangling one. That is
precisely why `N11` states "the entry holds the key", and why four separate STRONG shares exist at all. It is also
the real root under `F1`: two caches each hold a strong share, neither can ask which of the two is "outside", and
there is no weak handle to make one of them non-owning. The group below is the fallback; the primary shape is the
death announcement of `graphics-2026-12-10-residency-lifetime-proposal.md`, and `T98` should take that one.

The fix therefore does not add `weak_ptr` to the intrusive pointer. It makes the HOLD SHARED: one process-wide
`detail::ResidentScope` per value address, a registry storing `std::weak_ptr<Scope>` (a standard pointer, so a weak
reference exists), and one `std::shared_ptr<Scope>` per backend entry; the scope holds the value once. Then:

- `value.useCount() == 1` keeps its EXACT meaning — "nobody but the residency scope names it" — **for every device
  at once**, so the sweep condition does not change its spelling; only who holds it becomes shared. The program
  table's `shares > entries` census collapses into the same comparison;
- address reuse stays impossible while a scope exists (the scope holds the value), and a stale `weak_ptr` at a
  reused address simply fails to lock, so a new scope is created for the new value;
- `ensure`/`erase` take the registry's mutex once per entry created/destroyed, never per frame; the sweeps never
  touch it (they read the value's own counter);
- the `StreamEntry::source` variant and `hostHoldsLiveCopy` become `scope->value()`, so `useCount() > 1` finally
  means what its comment says: a holder outside the residency scope, of the buffer's live revision.

What it does not buy: ONE upload for a value across two devices. Each device keeps its own stream table and its own
`VkBuffer` (two devices, two handles), so shared content on two devices still costs two copies; the scope fixes
when an entry ENDS, not how many copies exist.

Rejected: giving `RefCounted` a weak reference (a control block, or a weak count on every Vine object) would cost
layout/ABI and per-object bytes, and it would still not answer the sweep's question - a weak reference cannot
ENUMERATE holders, so "is anybody outside the table still naming this" would remain a registry's job. The registry
is the mechanism; the weak reference would only be a second one.

### 9.1 How the industry answers the same question

The mechanisms below are summarised as patterns, not quoted APIs; each is stated at the level a design argument needs.

1. **Deferred destruction is universal, and Vine already has it.** Every shipping engine frees a GPU object only after the
   submission that last named it has completed - a fence / submission index / N-frames-in-flight rule (UE's RHI release
   queues, wgpu's `used_resources` per submission index, Frostbite-style per-frame resource lists, Filament's deferred
   driver commands). That is exactly `RetirementQueue`'s park; it is not where `F1` lives.
2. **Residency ends by an explicit RELEASE EVENT, not by asking the refcount.** The owner of content (the asset system,
   the render-thread enqueue, `destroy()`/`Release()`) SAYS when it is gone; the engine does not try to derive "nobody
   uses it" from a strong count. This is the sharpest difference from Vine's design: `ADR-2026-11-10` made residency
   follow holdings precisely so there would be no manager, so Vine's only answer for a dropped object is the frame-end
   sweep - which is why a second device is where it breaks.
3. **GPU resources are per device; shared content is DUPLICATED per device.** Cross-device sharing of one GPU object
   does not exist in practice (a `VkBuffer`/`MTLBuffer`/`ID3D12Resource` belongs to one device); multi-window/multi-GPU
   engines either use ONE device with many surfaces (the usual answer) or upload once per device. Vine's per-device
   tables are the industry shape; only the *lifetime* question is Vine-specific.
4. **Weak references live in asset REGISTRIES, keyed by id/path, not by address.** UE's `TWeakObjectPtr`, Unity's
   `WeakReference`, Bevy's `WeakHandle`, Godot's `WeakRef` all answer "is this asset still loaded" for a registry -
   and the registry is per process/device, not per GPU resource. A registry keyed by an address cannot use them for
   the reason `ADR-2026-11-09` recorded (address reuse).
5. **When residency is accounted rather than driven, it is a counted HANDLE, not a weak pointer.** The D3D12
   residency-manager pattern (the DirectX-Graphics-Samples MiniEngine lineage) gives a resource a refcounted residency
   handle shared by every owner and managed against the device budget (`Evict`/`MakeResident`); this is the same
   concept as the `ResidentGroup` of §9: one shared record per key, holders counted in it, and the record - not a weak
   reference - is what a reclamation decision reads.

**What that implies for `F1`.** Industry would fix it with (2), not (1)/(4)/(5): a content object that is destroyed or
released says so, and every device that caches it is told - the asset-manager shape. Vine deliberately has no
back-pointer from content to devices (`graphics-threading.md`, and `Node`'s "there is no back-pointer, deliberately"),
so the event has nowhere to travel. Two ways remain: give the host a process-level notification (a content-lifecycle
registry) or share the hold (the group of §9). Both are more machinery than `F1`'s trigger warrants today; the
one-paragraph narrowing of the promise stays the cheapest honest answer, and the group is the shape to build if a
two-device host appears.

### 9.2 OSG: the ancestor, and why it never had `F1`

OSG belongs beside this page because Vine's scene vocabulary descends from it (`Geometry` + one array per binding +
primitive sets, a `StateSet`-shaped fold), while its resource answer is the opposite one. Read as patterns, not as API.

- **OSG draws the LIVE graph.** `Geometry::drawImplementation(State&)` reads the arrays and the primitive sets from the
  object the call arrived on; nothing about the object is carried to a recording side. There is therefore no "geometry
  revision" for a backend to compare, and replacing an array (`setVertexArray(newArray)`) is seen on the very next
  draw with no announcement at all - the identity-change half of §5 is free by construction.
- **What IS announced is only what a VALUE-keyed cache would otherwise serve stale**: `BufferData::dirty()` makes the
  next draw re-upload the buffer object; `Drawable::dirtyDisplayList()` invalidates a compiled display list (the
  default draw path); `Drawable`/`Node::dirtyBound()` refreshes the cached bound. That is the same split this review
  found in Vine - object identity needs nothing, an in-place byte edit needs a dirty mark, a bound needs its own -
  reached without a revision counter and without an engine-side fact table.
- **A buffer object lives on the ARRAY, one per graphics context.** `osg::Array` keeps its per-context buffer objects,
  so two `Geometry`s sharing one array share the upload WITHIN a context, and two windows (two contexts) get two
  handles over one array. Sharing content across contexts is thus the ordinary case, with no accounting at all: each
  context creates, keeps and drops its own handles.
- **Reclamation is object- and context-shaped, not a census.** The last unref of a `Referenced` object goes to the
  `DeleteHandler` (retained for N frames, flushed per frame); `GLObjectsVisitor` / the viewer's context release walks
  the graph and releases GL objects when a context goes away. There is no frame-end "is anybody else holding this"
  walk, because there IS no separate holder to ask about: the buffer object belongs to the array and the array dies
  with its users.
- **The bill is threading.** The renderer needs the graph in hand, so OSG renders live; its pager is the guarded
  exception (observer handles, ref mutexes), and there is no snapshot a second thread records from. Vine's value seam
  is the modern answer to that (Filament- / wgpu-shaped), and the revision/announcement split is its price.

**What this means for `F1`.** `F1` is not a defect of the scene graph; it is the price of the snapshot/value seam: a
recording side that does not read content must be TOLD what it names, and "told" happens per device. OSG buys "no
telling" by drawing the graph live and resolving sharing inside the array; Vine buys a content thread and a recording
thread and pays the telling. Within that trade the conclusion of §9.1 stands: a content object that goes away must SAY
so to every device (OSG says it by walking the graph at context release) - and the group is the shape for the case
where nobody can walk.

### 9.3 What the group is NOT, and what the alternatives cost

- **It is not "one `shared_ptr` per object".** A `ResidentGroup` exists per **residency episode** — from the first
  backend entry that names a value to the last one that does — so a value never uploaded has none, and a re-uploaded
  `Buffer` address reuses its group while any entry still names it. Per ENTRY the cost is one pointer, exactly what
  the direct `intrusive_ptr` costs today; per episode it is one `make_shared` allocation, the same order as the map
  node every alternative needs (residency accounting cannot avoid one shared record per value).
- **The weak reference is the reason to use `std::shared_ptr` at all** — and it is the backend's own existing
  vocabulary: the geometry/stream tables already hold `std::shared_ptr` entries and park on `std::weak_ptr`
  (`ContentCaches.cpp:330-350`, the `releaseLater` probe), so a weak-keyed registry adds no second ownership
  vocabulary. `intrusive_ptr` has no weak counterpart, so the only intrusive spelling of the same registry is a
  hand-written count table whose every decrement must run before the value's share drops — an invariant a later
  member reorder can break silently (`G11`), where the group gets it from the language.
- **Deleted by the group**: the program table's `ProgramCensus` (`ContentCaches.cpp:716-745`) collapses into the
  same `value.useCount() == 1` comparison, and the "one entry's own share is 1" arithmetic disappears.
- **Rejected**: a weak reference on `RefCounted` (per-object bytes and ABI for every Vine object, and a weak
  reference cannot ENUMERATE holders, so the registry would still exist); a resident counter INSIDE the SDK value
  types (`Buffer`, the descriptions, `Texture`) — backend residency state would live in `base`/`graphics`, the wrong
  subject (`G2`, `G13`); a `releaseAllContent()` safety valve — it hides the symptom while the probe keeps the
  defect.
- **Rejected too: making the SDK values `shared_ptr`-owned** (the natural way to get a weak handle to them). It does
  not answer the sweep — one refcount still cannot distinguish "an entry holds it" from "the host / a snapshot holds
  it"; only a separate record (group or count) or a weak ENTRY can, and a weak entry is the worse trade: it gives up
  the property `ADR-2026-11-09` bought, i.e. that the address cannot be recycled while a key exists, so a new object
  at a predecessor's address would read an old entry again (the `Z12` defect). And the cost lands on the wrong axis:
  a control block per OBJECT (every transient `Buffer` the FPS readout builds) plus a 16-byte handle in every
  `DrawItem`, `AttributeChannel`, `Primitive` and snapshot copy, i.e. per object and on the content path, where the
  group is one record per RESIDENT key and a never-drawn value pays nothing. `Buffer.hpp`'s own note ("the repo's
  rule is `intrusive_ptr` for reference-counted Vine objects") and `intrusive_ptr.hpp:14-17` ("no separate control
  block, so construction is allocation-free") are the rule this would overturn for no gain on `F1`.


### 9.4 Cardinality (the "one more smart pointer per object?" question)

- **Per ENTRY**: the `shared_ptr` spelling grows it by ONE WORD — `std::shared_ptr` is two words (pointer + control
  block reference) where `intrusive_ptr` is one (`intrusive_ptr.hpp:18-20`), so 8 B per entry on a 64-bit target.
  The intrusive-group variant (`intrusive_ptr<ResidentGroup>` + a registry of raw pointers whose erase-on-zero runs
  under the registry mutex) keeps the entry at one word and drops the control block, at the price of the ordering
  invariant §9.3 named.
- **Worked number** — 10,000 `Buffer`s + 5,000 `Geometry`s, all resident, one device (x86-64, `libstdc++` /
  MSVC): 5,000 description groups + 10,000 buffer-address groups = **15,000 groups**, against 15,000 table entries.
  The `shared_ptr` variant costs 15,000 × 8 B (entry word) + 15,000 × ~32 B (`make_shared` block = group + control
  block) + 15,000 × ~48 B (registry node; ~1 MB with buckets) ≈ **1.5–1.7 MB, ~30,000 small allocations**. The
  intrusive-group variant is ≈ **1.2–1.4 MB** (no control block, no entry word) with the same 15,000 nodes. For
  scale: 10,000 buffers of 1 KB each are 10 MB of uploads, so the ledger is ~15%; 10,000 buffers of 64 B each put
  the ledger in the same order as the data — that scene should be one arena, which `T74` already rewards.
- **Steady state is free**: the group and its node are keyed by ADDRESS, so a buffer edited every frame reuses them
  (no allocation per revision); a fresh buffer per frame pays one group + one node, exactly the episode its
  `Buffer`, description and entry already cost.

- **Per RESIDENT KEY**: one group (or, for the count-table alternative, one map node). "Key" is the table's key, not
  the host's object count: one live `GeometryDescription` (a geometry that bumped a thousand revisions still has ONE
  resident description at a time), one resident `Buffer` ADDRESS (a buffer edited every frame keeps one group across
  revisions — the group is keyed by address, the stream entry by `(address, revision)`), one program description, one
  `Texture`. A value never drawn/uploaded has none. Two devices sharing one value share ONE group and hold two
  entries.
- So the extra records are O(#resident keys) — the same set the caches' own maps already hold — not O(#objects),
  not O(#revisions), not O(#devices).
- **No lazy promotion**: the group must exist from the first entry, because a later second entry cannot rewrite the
  first one (an entry is immutable and may be borrowed by a frame that is recording). A single-device host therefore
  pays the record too; the honest alternative is a cheaper record (a count-table node), not a zero-cost path.
- The group type is per value kind (`ResidentGroup<V>` + a registry per `V`) because `intrusive_ptr<const void>`
  cannot exist — `RefCounted` is CRTP with no common base (`RefCounted.hpp:11-22`). Five instantiations
  (`GeometryDescription`, `ShaderProgramDescription`, `Texture`, `Buffer<float>`, `Buffer<uint32_t>`).


