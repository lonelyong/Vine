# base/core weak reference: a thread-safe monitor for reference-counted objects

> **Status**: draft (design only; no implementation yet - `WeakRefCounted` and `weak_intrusive_ptr` are planned and tracked by backlog `T1`)
> **Last verified**: 2026-12-18
> **Scope**: the thread-safe weak-reference capability for `base/core` reference-counted objects: a `WeakRefCounted<Derived>` mixin, its allocation-co-located monitor block, and the `weak_intrusive_ptr<T>` handle (`lock()`, `expired()`). It changes no existing type (`RefCounted`, `intrusive_ptr`, `Lease` stay as they are) and does not change the residency tables' liveness rule (`../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`).
> **Sources**: `src/base/core/sdk/vine/RefCounted.hpp`, `src/base/core/sdk/vine/intrusive_ptr.hpp`, `src/base/core/sdk/vine/Lease.hpp`, `tests/test_core/LeaseTest.cpp`
> **Backlog**: `../backlog/base-core.md` `T1`

## 1. Overview

### 1.1 Problem and background

`RefCounted<Derived>` (`RefCounted.hpp`) keeps one atomic strong count inside the object (`refs_`) and is paired with `intrusive_ptr<T>`; the last `intrusive_ptr_release` deletes the object. A thread that wants a non-owning reference has only `raw_ptr<T>` (a borrow with no validity answer) or `Lease<T>`. `Lease<T>` (`Lease.hpp`) answers one question - "is the owner still alive at this load?" - through an atomic pointer in a shared `detail::LeaseCell<T>`; its `get()` returns a `raw_ptr` and never extends a lifetime, so it cannot be upgraded to ownership.

The missing capability is a weak reference that supports an atomic **upgrade** from any thread: the handle does not keep the object alive, but `lock()` either returns an owning `intrusive_ptr<T>` that is guaranteed alive, or an empty pointer because the object was already destroyed. This is the shape `std::weak_ptr::lock()` has over a `std::shared_ptr` control block.

The obvious implementations fail on the one race that defines the problem (the 2008 boost-users thread, Peter Dimov's reply). A last strong release on thread A and `lock()` on thread B need a single linearization point: B gets either an owning reference that keeps the object alive, or null. A monitor that stores a target pointer and lets `lock()` read it and then `intrusive_ptr_add_ref(target)` lets A free the object between the load and the increment. A monitor whose destructor (or a member subobject's destructor) clears the target invalidates weak pointers too late: when the destructor has begun, the storage is about to be released and the clearing is not atomic with the strong count's `1 -> 0` transition. A `RefCounted` delete-on-zero cannot host that point either: its counter lives inside the object, so the counter's storage disappears with the object.

`RefCounted<Derived>` itself is not changed to carry weak support for every type: `ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` rejected putting a control block pointer on every reference-counted type for the four watched residency values, because the types that never need weak references would all pay. This design therefore adds an opt-in mixin whose cost is paid only by the types that choose it, and leaves `RefCounted` and `Lease` untouched.

### 1.2 Goals

- **Thread-safe upgrade**: `lock()` from any thread returns an `intrusive_ptr<T>` that keeps the target alive, or empty when the target is destroyed; safe against a concurrent last strong release (no use-after-free, no resurrection).
- **No cost to the strong path**: one relaxed atomic RMW per `intrusive_ptr` copy and one acq_rel RMW per release, as `RefCounted` has today; no pointer chase to a separate block; `sizeof(Derived)` unchanged.
- **No allocation and no lock in `lock()`**: one relaxed load when the target is dead; one acquire CAS when it is alive.
- **No death callbacks**: the destruction path calls nothing, takes no lock and walks no list; weak handles observe expiry by asking (`lock()` / `expired()`), matching the no-callback rule recorded in `ADR-2026-12-10`.
- **Destruction unchanged**: the object's destructor runs on the thread of the last strong release even while weak handles exist; only storage reclamation waits for the last weak handle.
- **Opt-in only**: existing `RefCounted` types keep their layout, allocation and costs; a type explicitly chooses `WeakRefCounted<Derived>`.
- **One allocation**: monitor and payload share the allocation made by `new`; no second heap block.

### 1.3 Non-goals

- No change to `RefCounted<Derived>`, `intrusive_ptr<T>`, `Lease<T>`, `Object` or the ownership vocabulary's spellings (`intrusive_ptr`, `raw_ptr`, `std::shared_ptr<const T>`, `std::span`).
- No death notification or observer list: a cache that needs "did it end?" at its own frame end stays on `Lease` (`ADR-2026-12-10`).
- No conversion to/from `std::weak_ptr`, and no weak base/derived casts: `weak_intrusive_ptr<T>` names the complete allocated type (see `C7`).
- No array support, no placement or `make_shared` construction, no custom allocator hook.
- No lazy monitor allocation: a `WeakRefCounted<Derived>` instance pays the header whether or not a weak handle is ever made.

### 1.4 One-paragraph conclusion

**Add an opt-in `WeakRefCounted<Derived>` mixin that adds no member; a `detail::MonitorBlock` with two atomic 32-bit counters (`strong`, `weak`) is co-allocated immediately before the object by the mixin's class-scope `operator new`; `weak_intrusive_ptr<T>` holds the object pointer, and `lock()` performs one CAS on the block's `strong` count (0 -> empty; nonzero -> +1 and an `intrusive_ptr<T>` adopting it); the last strong release destroys the payload in place and then drops the block's implicit weak count, and the last weak handle drops the block and frees the allocation. The strong path stays one atomic RMW, `sizeof(Derived)` is unchanged, and `lock()` is allocation-free and lock-free.**

## 2. Design Points

### 2.1 A monitor block is the control block, not a synchronization monitor (G1, G4, G12)

- **What it is**: "monitor" names the small reference-count block in the Boost `intrusive_monitor` sense. The planned internal type is `detail::MonitorBlock`; the planned public names are the mixin `WeakRefCounted<Derived>` (counterpart of `RefCounted<Derived>`) and the handle `weak_intrusive_ptr<T>` (counterpart of `intrusive_ptr<T>`), declared in one new planned header in `src/base/core/sdk/vine/` (the header is not in the tree yet; its planned signatures are the code block in `4.2`).
- **Why**: `WeakRefCounted` states the capability beside the type's other base, `weak_intrusive_ptr` names the handle the way `std::weak_ptr` and the 2008 Boost proposal use "weak", and `detail` keeps `MonitorBlock` private so it never enters the public spelling. "Monitor" records the origin without claiming a mutex: the block contains no lock.
- **Boundary**: the block owns two counts only - no target pointer, no callback, no list, no lock. Everything else stays on the payload object.

### 2.2 The count rule: two counters, one linearization point (G1, G4, G10)

| Operation | Effect | Memory order |
|---|---|---|
| adopt (`intrusive_ptr_add_ref`) | `strong += 1` | `relaxed` |
| release (`intrusive_ptr_release`) | `strong -= 1`; if it was 1, destroy the payload | `acq_rel` |
| weak mint / copy | `weak += 1` | `relaxed` |
| weak drop | `weak -= 1`; if it was 1, free the allocation | `acq_rel` |
| `lock()` | if `strong > 0`: `strong += 1` by CAS and return owning pointer, else empty | success `acquire`, failure `relaxed` |
| `expired()` | snapshot `strong == 0` | `relaxed` |
| allocation creation | `strong = 0`, `weak = 1` | before the payload constructor |

- **Last strong release**: `if (strong.fetch_sub(1, acq_rel) == 1) { destroy payload; if (weak.fetch_sub(1, acq_rel) == 1) free allocation; }`. Exactly one thread observes the `1 -> 0` transition and only that thread destroys the payload (`N5`).
- **Initial `strong = 0`** is the state `RefCounted` already starts in before the first `intrusive_ptr` adopts the object; `new` alone does not create a strong reference. **Initial `weak = 1`** is an implicit token held by the allocation, so a handle minted in the payload's constructor or destructor counts correctly, and the block survives the payload's destruction until the destructor finishes and the implicit token is dropped (`N1`, `N2`).
- **`weak` is the storage keeper**: `weak > 0` means the allocation and its counters remain valid; when it reaches 0 there is no handle and no implicit token left, so no one may read the block and the allocation is freed.
- **One rule, two storage layouts**: `RefCounted` uses the same rule for its single in-object counter (relaxed increment, acq_rel decrement, last one destroys). A shared detail helper holds the atomic protocol so memory-order logic is written once and `WeakRefCounted` does not become a second counting implementation (`G1`).

### 2.3 Storage: a co-allocated header before the payload (G10, G14)

```
allocation  = matching ::operator new(header_offset + size)    // one block
base        = allocation start
MonitorBlock= base                                               // 8 bytes: two atomic<uint32_t>
padding     = align_up to alignof(Derived)                       // header_offset = round_up(8, alignof(Derived))
payload D*  = base + header_offset                               // what `new D` and intrusive_ptr<T> hold
```

- **`WeakRefCounted<Derived>` is an empty base**. It has no members and provides class-scope `operator new` / `operator delete`, the hidden friends `intrusive_ptr_add_ref` / `intrusive_ptr_release`, `weakRef()` and `useCount()`. Because it is empty, `sizeof(Derived)`, `alignof(Derived)` and member layout are unchanged (empty-base optimisation); the object layout does not move.
- **`operator new`** computes `header_offset = round_up(sizeof(detail::MonitorBlock), alignof(Derived))` at compile time, allocates `header_offset + size` through the matching global allocation function (the `align_val_t` form when `alignof(Derived) > __STDCPP_DEFAULT_NEW_ALIGNMENT__`), placement-constructs `MonitorBlock{0, 1}` at the base, and returns `base + header_offset` (the payload pointer).
- **`operator delete`** comes in the four C++17 forms (unsized, sized, aligned, sized aligned); each recovers the base by subtracting `header_offset` and calls the matching global deallocation. The compiler also calls it when `Derived`'s constructor throws; the payload was never constructed, so freeing the block is the whole cleanup. The array forms `operator new[]` / `operator delete[]` are deleted: an array cannot be owned by one `intrusive_ptr`.
- **Why the header is before the payload, not a member of `WeakRefCounted`**: a member in a base is destroyed while `~Derived()` runs, but a weak handle must still read `strong` after destruction to answer `lock()` with empty. With the block outside the payload object's lifetime, `intrusive_ptr_release` runs `static_cast<Derived*>(p)->~Derived()` and only then drops the implicit weak token; the payload's lifetime ends inside the block's lifetime, and no `std::atomic` is ever accessed past its lifetime. A stored pointer field to a separate monitor is rejected because every strong operation would load it and chase it, and a second allocation would be paid by every object (`G10`, `G14`).
- **Why before and not after**: the displacement is a compile-time constant either way, but placing the block immediately before the object keeps it adjacent to the object's first cache line for small types (no separate pointer, no dependent load); the payload pointer returned by `operator new` is the same value `intrusive_ptr` has always held.
- **Boundary**: the header exists only for instances created by scalar `new` through this mixin (`C6`, `P1`); the block is not part of `Derived`'s members and does not depend on its destructor beyond the explicit call in the last release.

### 2.4 `lock()`: the linearization point (G4, G10)

```cpp
// header = monitorOf(px_) - constant displacement, no stored pointer
std::uint32_t n = header->strong.load(std::memory_order_relaxed);
for (;;) {
    if (n == 0)
        return intrusive_ptr<T>();                     // dead: nothing to acquire
    if (header->strong.compare_exchange_weak(n, n + 1,
            std::memory_order_acquire, std::memory_order_relaxed))
        return intrusive_ptr<T>(px_, /*add_ref=*/false);  // adopts the +1
}
```

- **Why it is correct**: the successful CAS and the last release's `fetch_sub(1)` are operations in the same single modification order on `strong`. A CAS that succeeds reads `n > 0` and writes `n + 1`; if it were ordered after the `1 -> 0` decrement it would read 0 and fail, and 0 is absorbing because no operation ever increments from 0 (`lock()` refuses; `intrusive_ptr_add_ref` is only called by a holder of an existing strong reference). So a successful CAS is ordered before the decrement, that decrement sees a count above 1 and does not destroy, and the returned `intrusive_ptr` owns a real strong reference. A CAS that fails and reads 0 has observed the final state and returns empty.
- **Memory orders**: success is `acquire` so the new owner sees writes published before the count it read (the releasing side's `acq_rel` release chain); failure is `relaxed`, because the retry only needs the updated value; the initial load is `relaxed`, because only a 0 ends the loop without a successful CAS. `expired()` is `strong.load(relaxed) == 0`.
- **Performance**: dead path is one relaxed load and no write; live path is one successful CAS; under contention the CAS retries without allocating or blocking. No lock, no callback, no allocation.
- **Boundary**: the returned `intrusive_ptr<T>(px_, false)` adopts the incremented count without another RMW; its later release uses the ordinary `intrusive_ptr_release` path. The handle exposes no `get()`/`operator->`, so a raw pointer to the payload never escapes.

### 2.5 Exit: destroy the payload, then release storage (G10, G11)

- **The release body** (the only place the payload is destroyed):

```cpp
if (header->strong.fetch_sub(1, std::memory_order_acq_rel) != 1)
    return;
const_cast<Derived*>(self)->~Derived();              // payload lifetime ends here
if (header->weak.fetch_sub(1, std::memory_order_acq_rel) == 1)
    deallocate_allocation();                        // monitor block and payload bytes
```

- **Destruction semantics unchanged**: the payload's destructor runs exactly once, on the thread that dropped the last strong reference, and does not wait for weak handles. Weak handles only delay the return of the allocation bytes: while any handle exists `weak > 1`, so the implicit token is consumed by the last release and the last handle drop later frees the block.
- **No callback**: nothing is notified, no list is walked, no lock is taken and no allocation happens on this path; `ADR-2026-12-10`'s no-callback rule is kept, so a destructor cannot re-enter a cache lock from here. Weak handles that outlive destruction observe empty on their next `lock()` after one relaxed load.
- **Weak drop** is `if (weak.fetch_sub(1, acq_rel) == 1) free allocation`; **weak copy** is `weak.fetch_add(1, relaxed)`.
- **Constructor throw**: `derived`'s constructor throwing after `operator new` returned invokes the matching `operator delete`, which frees the block; no payload destructor runs. `MonitorBlock` is trivially destructible (two `std::atomic<std::uint32_t>`), so no destructor call is owed before the deallocation.

### 2.6 The weak handle contract (G4, G6)

- **`weak_intrusive_ptr<T>` is a small value**: one `T*` (null or the payload pointer). It is constructed from `const intrusive_ptr<T>&` (increments `weak`; the owner must be live and not concurrently mutated), by copying/moving another handle, or empty (`nullptr`/default). It has `reset()`, `swap()`, `lock()`, `expired()`; destructor and assignment drop the count. It has **no `get()`, no dereference, no release**, so the only path to the object is `lock()` returning an owning pointer (`R8`).
- **`expired()`** is a snapshot: `strong == 0` read with one relaxed load. A `true` answer is final (0 is absorbing); a `false` answer does not pin the object and may become `true` immediately after; callers that need to use the object call `lock()` at the decision point.
- **Minting from the object**: `WeakRefCounted<Derived>::weakRef()` returns `weak_intrusive_ptr<Derived>` (non-const) or `weak_intrusive_ptr<const Derived>` (const). It is valid from any member, including the destructor body: the implicit weak token is still held until `~Derived()` returns, and `lock()` in that window returns empty because `strong` is already 0 when the last release destroys.
- **Thread rules**: the atomics make separate weak handles safe to copy, drop, `lock()` and `expired()` on different threads concurrently. A single `weak_intrusive_ptr` object is not an atomic value: concurrent mutation of the same handle object needs external synchronisation, the same rule `std::weak_ptr` states. `intrusive_ptr` objects keep their existing rule.
- **Types**: `T` must be the complete type whose `WeakRefCounted<Derived>` base supplied the allocation, optionally cv-qualified; `weak_intrusive_ptr<Base>` is refused at compile time and there is no converting constructor between weak handles of different types. No raw-pointer constructor exists: minting happens through `intrusive_ptr<T>` or `weakRef()`.

### 2.7 Opt-in: a second mixin, not a flag on `RefCounted` (G1, G8, G10, G14)

- **Two storage layouts, one rule**: `RefCounted<Derived>` remains the zero-cost strong-only mixin (its in-object `refs_` and delete-on-zero are untouched); a type that needs weak handles derives from `WeakRefCounted<Derived>` instead, never from both (`C7`). Both define the same hidden ADL friends, so `intrusive_ptr<T>` and `make_intrusive<T>` work with no call-site change (`R5`).
- **Why not `RefCounted<Derived, bool>`**: a template flag would fold an allocation protocol into the strong-only contract every existing type uses, and would spread a storage choice through every conditional member of one template. A separate mixin makes the allocation contract visible in the base list (`C6`).
- **Why not pay in every `RefCounted`**: `ADR-2026-12-10` rejected a per-`RefCounted` control block for the watched residency values because the majority of `RefCounted` types never need weak references; that rejection stands. A `WeakRefCounted<Derived>` instance pays the header bytes, one extra weak `fetch_sub` on the destruction path, and the construction contract `C6`; its strong path pays no extra RMW and no stored pointer.

### 2.8 Relationship to `Lease` and the ownership vocabulary (G1, G4, G6)

- **`Lease<T>` answers liveness only** and is deliberately not upgradeable: no strong count, a shared `detail::LeaseCell<T>` allocated per watched value, and `get()` answers "alive at this load" for a `raw_ptr`. `weak_intrusive_ptr<T>` answers "can I acquire ownership?" and keeps the allocation while a handle exists. A consumer that only asks whether a cache's value ended stays on `Lease` (`ADR-2026-12-10`; `Lease.hpp`), and the residency tables and the four watched values do not switch.
- **Vocabulary**: the four ownership/borrow spellings (`intrusive_ptr`, `raw_ptr`, `std::shared_ptr<const T>`, `std::span`) stay; `weak_intrusive_ptr<T>` is added as the one weak spelling for `RefCounted` objects, named beside `intrusive_ptr<T>` (`G6`). `Signal`'s and appfw's `std::weak_ptr` lists belong to `std::shared_ptr`-owned state (`Signal.hpp`) and are not migrated here (`G5`).

### 2.9 Performance budget the implementation must measure (G10)

No code is landed yet; the numbers below are the design's testable expectations for the backlog implementation batch (`T1`), not measurements:

- strong copy: one relaxed `fetch_add` on `strong` (one `lock xadd` on x86-64), same as `RefCounted::addRef`; no extra load because the header displacement is a compile-time constant; no second allocation;
- last strong release: one `acq_rel` `fetch_sub` on `strong`, then one `acq_rel` `fetch_sub` on `weak` (also when no weak handle was ever made: `weak` starts at 1);
- live `lock()`: one successfully acquired CAS (`acquire`); dead `lock()`: one relaxed load with no write;
- handle copy/drop: one `relaxed` / one `acq_rel` RMW on `weak`;
- `expired()`: one relaxed load;
- allocation size: `sizeof(MonitorBlock)` (8 bytes) rounded up to `alignof(Derived)`; `sizeof(Derived)` unchanged;
- no mutex, no allocation and no callback in any of the operations above.

### 2.10 Allocation contract and construction (G4, G10, G11)

- **What stays legal**: scalar `new Derived(...)` and `make_intrusive<Derived>(...)`; they call the mixin's class-scope `operator new`, which attaches the header. `WeakRefCounted<Derived>` defines class-scope `operator new` (normal and aligned), the four `operator delete` forms and deletes `operator new[]` / `operator delete[]`.
- **What is refused or forbidden**: placement `new (p) Derived`, nothrow `new(std::nothrow)` and array `new Derived[n]` fail to match the mixin's overload set at compile time; `std::make_shared` / `std::allocate_shared` placement-new the payload into their own allocation and bypass the class allocation function, so they are forbidden for these types (`C6`); a class that declares its own `operator new` / `operator delete` hides the mixin's and is forbidden; stack and member construction are forbidden (it has no header to find).
- **Destructor access**: the last release calls `static_cast<Derived*>(p)->~Derived()`, so `~Derived` must be accessible from the mixin, the same contract `RefCounted`'s `delete` has today. `~WeakRefCounted()` is protected defaulted; copy and move are deleted like `RefCounted`.
- **Count width**: `strong` and `weak` are `std::atomic<std::uint32_t>`; reaching `UINT32_MAX` is outside the contract (`C8`). `useCount()` returns `unsigned long` by casting, matching `RefCounted::useCount()`'s return type.

### 2.11 Limits the design keeps explicit (G4, G11)

- **No death notification**: there is no `onExpire` callback and no list; a consumer that must react at the instant of death without polling is outside this design (a separate mechanism, reopen question in `9.2`).
- **`expired()` is not a reservation**: only `lock()` acquires ownership; a `false` from `expired()` says nothing about the next instruction.
- **Post-destruction storage**: the payload's destructor has released what it owns, but the payload's bytes (including inline data) stay allocated until the last weak handle drops. Large payloads should keep big buffers out of line (as `Buffer.hpp` and `Image.hpp` already do via their own heap storage) or use `Lease` if only liveness is needed.
- **Lifetime safety is not data-race safety**: a successful `lock()` keeps the object alive; concurrent calls into its methods still need the object's own synchronisation, exactly as with `intrusive_ptr`.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | `WeakRefCounted<Derived>` mixin and allocation protocol | Empty base giving the hidden ADL ref functions, class-scope `operator new`/`operator delete` that co-allocate the monitor header, `weakRef()` and `useCount()` | planned |
| F2 | `detail::MonitorBlock` counters | Two atomic 32-bit counters with `strong = 0`, `weak = 1` at creation and the transitions of `2.2` | planned |
| F3 | `weak_intrusive_ptr<T>` handle | Value handle with `lock()`, `expired()`, copy/move/drop and no raw pointer access | planned |
| F4 | Destruction and reclamation | Payload destroyed at the strong `1 -> 0` transition before the implicit weak token is dropped; allocation freed at weak `1 -> 0` | planned |
| F5 | Thread safety and ordering | Lock-free `lock()` racing the last release; memory orders as in `2.4` and `2.5` | planned |

### 3.2 F1 `WeakRefCounted<Derived>` mixin and allocation protocol

- **Behaviour**: derives nothing; empty base with a protected defaulted destructor, deleted copy/move, class-scope `operator new`/`operator delete` (unsized, sized, aligned, sized aligned; array forms deleted), hidden friends `intrusive_ptr_add_ref` / `intrusive_ptr_release`, `weakRef()` (non-const and const) and `useCount()`. The allocation function reserves `header_offset + size` bytes, constructs `detail::MonitorBlock{0, 1}` at the base and returns `base + header_offset`; the deallocation functions subtract the offset. `sizeof(Derived)` and `alignof(Derived)` are unchanged (empty base).
- **Constraints**: `C1`, `C6`, `C7`, `C8`.
- **Requirements**: `R5`, `R6`, `R7`.
- **Acceptance**: `T4`, `T6`, `T7`.
- **Caveats**: `N1`, `N6`, `P1`, `P2`, `P7`, `P8`.

### 3.3 F2 `detail::MonitorBlock` count protocol

- **Behaviour**: `MonitorBlock` holds `std::atomic<std::uint32_t> strong{0}` and `weak{1}` and nothing else. `intrusive_ptr_add_ref` is `strong.fetch_add(1, relaxed)`; `intrusive_ptr_release` is the body of `2.5`; weak mint/copy is `weak.fetch_add(1, relaxed)`; weak drop is `weak.fetch_sub(1, acq_rel)` with free on old value 1. The block is placed in the allocation header by `F1`'s `operator new`, never in `Derived`.
- **Constraints**: `C1`, `C2`, `C3`, `C8`.
- **Requirements**: `R1`, `R2`.
- **Acceptance**: `T1`, `T3`, `T8`.
- **Caveats**: `N2`, `N4`, `N5`, `P6`, `P9`.

### 3.4 F3 `weak_intrusive_ptr<T>` handle

- **Behaviour**: one `T*`; constructors from `const intrusive_ptr<T>&`, from another weak handle, default and `nullptr`; copy/move/assign with `noexcept`; `reset()`/`swap()`; `lock()` as in `2.4`; `expired()` as in `2.6`; destructor drops `weak`. No `get()`, `operator*`, `operator->` or `release()`. Handles of different `T` do not convert. Copies of one handle are independent; separate handles may be used on different threads.
- **Constraints**: `C3`, `C4`, `C7`.
- **Requirements**: `R1`, `R2`, `R8`.
- **Acceptance**: `T1`, `T2`, `T5`.
- **Caveats**: `N3`, `P3`, `P4`, `P10`.

### 3.5 F4 Destruction and reclamation

- **Behaviour**: the last strong release destroys the payload in place (`static_cast<Derived*>(p)->~Derived()`), then drops the implicit weak token; when `weak` reaches 0 the allocation is freed through the matching global deallocation function. The destructor never waits for weak handles and calls nothing (`C5`); weak handles can outlive the payload and later `lock()` returns empty after one relaxed load. A constructor that throws is cleaned up by the compiler's call to the mixin's `operator delete` without a payload destructor.
- **Constraints**: `C2`, `C5`.
- **Requirements**: `R4`, `R6`.
- **Acceptance**: `T4`, `T6`, `T9`, `T10`.
- **Caveats**: `N1`, `N2`, `P5`, `P8`.

### 3.6 F5 Thread safety and ordering

- **Behaviour**: all operations on `MonitorBlock` are atomic; `lock()`'s successful CAS is ordered before any `1 -> 0` transition (proved in `2.4`) and its `acquire` makes preceding published writes visible; the release path's `acq_rel` operations make destruction and deallocation see prior writes; `relaxed`/`acquire`/`release`/`acq_rel` are the only orders used, with no `seq_cst`. Separate weak handles and separate `intrusive_ptr` copies are safe concurrently; the same handle object is a plain value and requires external synchronisation.
- **Constraints**: `C3`, `C4`.
- **Requirements**: `R1`, `R2`, `R4`.
- **Acceptance**: `T2`, `T5`, `T8`.
- **Caveats**: `N3`, `N4`, `P4`, `P10`.

## 4. Public Interface

### 4.1 Existing interfaces this design builds on

| Interface | Contract | Notes |
|---|---|---|
| `RefCounted<Derived>` | CRTP mixin with an in-object atomic strong count; protected destructor; hidden ADL friends; unchanged by this design | `src/base/core/sdk/vine/RefCounted.hpp` |
| `intrusive_ptr<T>` | single owning pointer calling `intrusive_ptr_add_ref(T*)` / `intrusive_ptr_release(T*)`; adopts a raw pointer by adding a reference; has a non-adding constructor `(T*, false)` used by `lock()` | `src/base/core/sdk/vine/intrusive_ptr.hpp` |
| `intrusive_ptr_add_ref` | ADL hook that increments the strong count; a hidden friend of the mixin | same |
| `intrusive_ptr_release` | ADL hook that decrements the strong count and destroys on the last one | same |
| `make_intrusive` | `new T(args...)` plus first `intrusive_ptr` adoption; works unchanged for a `WeakRefCounted<T>` type | same |
| `Lease<T>` | liveness-only borrowed handle over `detail::LeaseCell<T>`; no upgrade and no strong count | `src/base/core/sdk/vine/Lease.hpp` |

### 4.2 Planned public surface (draft, not yet in the tree)

| Interface | Contract | Notes |
|---|---|---|
| `WeakRefCounted<Derived>` | the opt-in weak-capable reference-counted base; empty; class-scope allocation functions; hidden ADL ref friends; `weakRef()`, `useCount()` | planned header in `src/base/core/sdk/vine/`; see the code block below <!-- drift-ok --> |
| `weak_intrusive_ptr<T>` | the weak handle: construct from `intrusive_ptr<T>` or a weak handle; `lock()`, `expired()`, `reset()`, `swap()`; no raw pointer escape | same planned header <!-- drift-ok --> |
| `detail::MonitorBlock` | internal header block: `std::atomic<std::uint32_t> strong{0}, weak{1}`; 8 bytes | not public; defined in the same planned header <!-- drift-ok --> |

The planned declarations (the header is not in the tree yet; its doxygen comments will restate the contracts of `2.2`-`2.7`):

```cpp
// Planned: one new header in src/base/core/sdk/vine/ (not in the tree yet)

template <typename Derived>
class WeakRefCounted {
  public:
    WeakRefCounted() noexcept = default;
    WeakRefCounted(const WeakRefCounted&) = delete;
    WeakRefCounted& operator=(const WeakRefCounted&) = delete;

    [[nodiscard]] weak_intrusive_ptr<Derived>       weakRef() noexcept;
    [[nodiscard]] weak_intrusive_ptr<const Derived> weakRef() const noexcept;
    [[nodiscard]] unsigned long                     useCount() const noexcept;

    static void* operator new(std::size_t size);
    static void* operator new(std::size_t size, std::align_val_t align);
    static void  operator delete(void* p) noexcept;
    static void  operator delete(void* p, std::size_t size) noexcept;
    static void  operator delete(void* p, std::align_val_t align) noexcept;
    static void  operator delete(void* p, std::size_t size, std::align_val_t align) noexcept;
    static void* operator new[](std::size_t) = delete;
    static void  operator delete[](void*) = delete;

    // hidden friends, the same ADL protocol as RefCounted:
    //   intrusive_ptr_add_ref(const WeakRefCounted*) noexcept
    //   intrusive_ptr_release(const WeakRefCounted*) noexcept

  protected:
    ~WeakRefCounted() = default;
};

template <typename T>
class weak_intrusive_ptr {
  public:
    using element_type = T;

    weak_intrusive_ptr() noexcept;
    weak_intrusive_ptr(std::nullptr_t) noexcept;
    weak_intrusive_ptr(const intrusive_ptr<T>& owner) noexcept;
    weak_intrusive_ptr(const weak_intrusive_ptr&) noexcept;
    weak_intrusive_ptr(weak_intrusive_ptr&&) noexcept;
    ~weak_intrusive_ptr();

    weak_intrusive_ptr& operator=(const weak_intrusive_ptr&) noexcept;
    weak_intrusive_ptr& operator=(weak_intrusive_ptr&&) noexcept;

    [[nodiscard]] intrusive_ptr<T> lock() const noexcept;
    [[nodiscard]] bool             expired() const noexcept;
    void reset() noexcept;
    void swap(weak_intrusive_ptr& other) noexcept;
};
```

### 4.3 Build contract

No build-file change is required beyond compiling the new header into `vn::Core` like `RefCounted.hpp` and `intrusive_ptr.hpp` (header-only, part of the existing library and install list). No macro, no ABI version number changes because no existing declaration or layout changes.

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

| # | Constraint |
|---|---|
| C1 | `MonitorBlock` lives in the allocation header, never in a `Derived` member or base subobject, and its lifetime strictly contains the payload's; `strong` counts strong owners and `weak` counts storage keepers (weak handles plus one implicit token). |
| C2 | Initial counts are `strong = 0`, `weak = 1`. Only a `strong` `1 -> 0` transition destroys the payload, exactly once, on the thread that performs it; only a `weak` `1 -> 0` transition frees the allocation. |
| C3 | `lock()` increments `strong` only by compare-exchange from a non-zero value; no operation increments `strong` from 0 (`0` is absorbing: no resurrection). |
| C4 | Weak minting requires a live strong reference or a call from within the object's lifetime (`weakRef()`); dropping a weak handle is valid from any thread. Separate handle objects are thread-safe; concurrent access to the same handle object needs external synchronisation. |
| C5 | The destruction path calls nothing: no callback, no lock, no allocation, no list walk; it runs `~Derived()` and decrements `weak`. |
| C6 | `WeakRefCounted<Derived>` objects are constructed only by scalar `new` / `make_intrusive` through the mixin's class-scope `operator new`. Stack, member, placement, nothrow and array `new`, `std::make_shared`, `std::allocate_shared` and a derived class's own `operator new` / `operator delete` are forbidden. |
| C7 | A type inherits exactly one of `RefCounted<Derived>` and `WeakRefCounted<Derived>`; `weak_intrusive_ptr<T>` accepts only `T` = that `Derived`, optionally cv-qualified, and no converting constructor exists between different `T`. |
| C8 | `strong` and `weak` are 32-bit atomics; overflow is outside the contract. `sizeof(Derived)` and `alignof(Derived)` are unchanged (empty base); the allocation grows by `header_offset`. |

### 5.2 Requirements

| # | Requirement |
|---|---|
| R1 | `lock()` races safely with the last strong release from any thread: the result is either empty or an `intrusive_ptr<T>` that keeps the payload alive; never a dangling pointer and never a resurrected object. |
| R2 | `lock()` allocates nothing and takes no lock; the dead path is one relaxed load; the live path is one acquire CAS; `expired()` is one relaxed load. |
| R3 | Strong operations remain one atomic RMW each (`relaxed` add, `acq_rel` release); no strong operation loads a stored block pointer. |
| R4 | The payload destructor runs at the last strong release even while weak handles exist; the allocation is reclaimed only at the last weak drop; ASan/LSan find no leak and no use-after-free. |
| R5 | `intrusive_ptr<T>` and `make_intrusive<T>` work unchanged for a `WeakRefCounted<T>` type through the same ADL contract as `RefCounted`. |
| R6 | Allocation, constructor-throw cleanup, over-aligned types and aligned deallocation all use matching global allocation functions; no wrong-size or wrong-alignment free. |
| R7 | `WeakRefCounted<Derived>` adds no data to `Derived`; `sizeof` and `alignof` equal the type without the mixin, and `useCount()` reports the strong count. |
| R8 | No raw pointer escape: the handle exposes no `get()`, dereference or release; the object is reachable only through `lock()`. |

### 5.3 Invariants

| # | Invariant |
|---|---|
| N1 | The monitor block is alive from before `Derived`'s constructor runs until after the last weak handle is dropped; the payload's lifetime is a strict interval inside the block's lifetime. |
| N2 | `weak >= 1` from allocation until the payload has finished destruction; afterwards `weak` equals the number of live weak handles. |
| N3 | A successful `lock()` means the payload was alive at the CAS and stays alive while the returned `intrusive_ptr` exists. |
| N4 | Once `strong` reads 0 it can never become non-zero again. |
| N5 | At most one thread observes the `strong` `1 -> 0` transition, and only that thread destroys the payload. |
| N6 | For a `WeakRefCounted<Derived>` type, the hidden ADL functions are found along that type's base chain and give `intrusive_ptr<T>` the same contract as `RefCounted<T>`. |

## 6. Caveats and Traps

### 6.1 Failure modes and their preventions

| # | Trap | How it fails | How to detect | How to prevent |
|---|---|---|---|---|
| P1 | Constructing a `WeakRefCounted` type off-heap or through `make_shared` / placement new | No monitor header precedes the payload; the first ref operation reads or writes unrelated bytes (heap corruption, undefined behaviour) | ASan/TSan fault at the first ref operation; review of construction sites | `C6`; deleted array operators; only `new` / `make_intrusive` in the code and tests |
| P2 | A `WeakRefCounted` type also declares its own `operator new` / `operator delete` | Hides the mixin's allocation functions; `new` allocates no header while the hidden friends read one | Link-time oddities or a heap-boundary failure; review of the class declaration | `C6`; the mixin's header comment names the prohibition; construction tests |
| P3 | Minting a weak handle from an unowned heap object or a raw pointer | No compile-time path exists; if an object is never adopted, `strong == 0`, so `lock()` is always empty and an abandoned handle keeps the header alive | `lock()` returns empty unexpectedly; allocation counter | `C4`; no raw-pointer constructor; mint only from `intrusive_ptr<T>` or `weakRef()` |
| P4 | Treating `expired() == false` as a reservation | The last strong reference can drop immediately after; a raw pointer kept beside the check races | TSan/ASan stress failures; review of call sites | Document the snapshot rule (`2.6`); always call `lock()` before using the object |
| P5 | Retaining a weak handle to a payload with large inline data | Destructor has run, but the payload's bytes stay allocated until the last weak handle drops | Heap profile; allocation-counter test | Keep large buffers out of line (as `Buffer.hpp` / `Image.hpp` do) or use `Lease` when only liveness is needed (`2.11`) |
| P6 | Lock contention on a very hot object | Successful CAS retries on contention; repeated `lock()`s write the same cache line | Profile shows retries; CPU burn on the shared count | Use `lock()` only at decision points and `expired()` for read-only checks; do not add more locking inside |
| P7 | Deriving from both `RefCounted<Derived>` and `WeakRefCounted<Derived>` | Two sets of hidden ADL friends become ambiguous (compile error at the first `intrusive_ptr<T>` instantiation) or two counters are maintained | Compile error; review of the base list | `C7`; a trait check in `weak_intrusive_ptr<T>` requires the `WeakRefCounted<Derived>` base |
| P8 | `~Derived` inaccessible to the mixin | The explicit `~Derived()` call does not compile when the release path is instantiated | Compile error at `intrusive_ptr` release instantiation | Keep `~Derived` public, the same requirement `RefCounted`'s `delete` already has |
| P9 | 32-bit count overflow | Counters wrap; premature destruction or free | Impractical to hit; debug-only assertion is possible | `C8` (out of contract); do not add a branch to the strong path for it |
| P10 | Destroying the payload manually while a strong reference exists | Violates death's single owner; a live `intrusive_ptr` later touches a destroyed payload | ASan/TSan on a test that breaks the contract | `C2`: only `intrusive_ptr_release` may destroy; never call `~Derived()` on a live object |

## 7. Rejected Options

### 7.1 Rejected alternatives

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Add weak counting to `RefCounted<Derived>` for every type | Pays the block/branch for all reference-counted types although most never need weak; contradicts `ADR-2026-12-10` option E (`G10`, `G14`) | `../decisions/ADR-2026-12-18-a-weak-reference-is-a-monitor-header-before-the-object.md` |
| D2 | Move the strong count into a separately allocated control block (`std::shared_ptr` model) | Every strong copy chases a stored pointer and touches a second cache line; adds a second allocation (`G10`) | same |
| D3 | Two counters as members of `WeakRefCounted`, with split destroy/deallocate | Counters' lifetime ends with `~Derived()` while `lock()` must read them afterwards (UB); grows the payload layout; still needs custom deallocation (`G1`, `G10`) | same |
| D4 | Allocate the monitor lazily on the first weak handle with a pointer member in the object | Adds a pointer member to every object (layout/ABI, decided by cost - `G14`); allocation on the weak path; atomic lazy-init protocol (`G10`) | same |
| D5 | Extend `Lease<T>` with an upgrade hook instead of a new handle | `Lease` has no strong count and its cell is per watched value; sharing one count with `RefCounted` would update a second counter on every strong op, and tables would pay for a capability they do not need (`G1`, `G14`) | same |
| D6 | Keep the strong count in the object and guard `lock()` with a mutex, pin count or hazard pointer | `lock()` adds two atomics or blocks; a preempted locker can block the last release (deadlock risk) (`G10`, `G11`) | same |
| D7 | Use `std::shared_ptr` / `std::weak_ptr` for the types that need weak | Changes the ownership vocabulary for these types, adds a control block per object, and leaves the existing intrusive ownership split (`G6`) | same |
| D8 | Parameterise `RefCounted<Derived, bool Weak>` | Folds an allocation protocol into the strong-only template every type uses and hides the contract behind a default argument (`G7`) | same |
| D9 | A `make_weak<T>()` factory that placement-news into a header allocation instead of class-scope `operator new` | Plain `new T` would silently bypass the header and create a corruption path; the class-scope operator makes the ordinary construction route correct (`G11`) | same |

## 8. Tests and Acceptance

### 8.1 Acceptance matrix

The suites below are planned with the implementation batch (`T1`); no test exists yet.

| # | Criterion | Test case or command |
|---|---|---|
| T1 | A live weak handle's `lock()` returns the same object and keeps it alive until dropped; after the last strong release `lock()` returns empty; default and `nullptr` handles are empty | `WeakReferenceTest.LockAcquiresWhileAliveAndAnswersNullAfterDeath`, `WeakReferenceTest.ADefaultWeakHandleIsEmpty` (planned) |
| T2 | A thread dropping the last strong reference while another calls `lock()`: every result is either empty or an object whose sentinel fields are intact; repeated under stress with TSan/ASan | `WeakReferenceTest.LockRacesWithTheLastReleaseAndNeverYieldsZombie` (planned) |
| T3 | Once `lock()` or `expired()` observes dead (`strong == 0`), no later `lock()` succeeds and the count never returns to nonzero | `WeakReferenceTest.DeadIsAbsorbing` (planned) |
| T4 | The payload destructor runs at the last strong release while weak handles still exist; the allocation is freed only when the last weak handle is dropped | `WeakReferenceTest.TheDestructorRunsBeforeWeakHandlesAreDropped`, `WeakReferenceTest.TheAllocationIsFreedAtTheLastWeakDrop` (planned) |
| T5 | Copies of one weak handle plus separately copied handles are copied, locked and dropped on many threads; counts return to zero with one deallocation; TSan clean | `WeakReferenceTest.SeparateHandlesAreSafeAcrossThreads` (planned) |
| T6 | An over-aligned type (`alignas(64)`) and a throwing constructor free the exact allocation (matching new/delete counters); placement, nothrow and array `new` are compile-time errors | `WeakReferenceTest.OverAlignedAndThrowingConstructionFreeCorrectly` plus compile-fail cases (planned) |
| T7 | `sizeof` and `alignof` of a `WeakRefCounted` type match the type without the base; `useCount()` reads the strong count | `WeakReferenceTest.TheMixinAddsNoObjectBytes` with static_asserts (planned) |
| T8 | Memory ordering: writes made before a strong release are visible through a successful `lock()` (acquire/release stress under TSan) | `WeakReferenceTest.ALockedObjectSeesWritesPublishedBeforeTheRelease` (planned) |
| T9 | A weak handle minted from the destructor body answers empty on `lock()` and does not keep the payload alive | `WeakReferenceTest.WeakFromDestructorAnswersEmpty` (planned) |
| T10 | Allocation counters return to zero after all weak handles drop; ASan/LSan report no leak; the destructor path calls no callback and takes no lock | `WeakReferenceTest.NoAllocationSurvivesTheLastWeakDrop` (planned) |

## 9. Status and Evolution

### 9.1 Current Status

Design only. This page, the decision record and the backlog entry are landed; no header, type or test exists yet. `RefCounted<Derived>`, `intrusive_ptr<T>` and `Lease<T>` are unchanged and all existing code keeps its current behavior and layout. `Lease` remains the liveness mechanism of the residency tables (`ADR-2026-12-10`).

### 9.2 Known Gaps and Backlog

- `../backlog/base-core.md` `T1`: implement the mixin, the monitor block, the handle, the tests of `8.1` and the measurements listed in `2.9`. Trigger: the first type that needs a thread-safe `lock()` upgrade (the consumer this design was requested for), or the next batch that takes the feature.
- Reopen the decision if a consumer needs death notification at the instant of death (this design deliberately has no callback), or needs weak casts between types (this design binds `T` to the complete allocated type), or a measured hot path shows the header layout costs more than a separately allocated control block.

### 9.3 Compatibility and Migration

- No existing public declaration, layout or ABI changes; existing `RefCounted` types are untouched and binary-compatible.
- To move a type to the weak-capable mixin: replace `RefCounted<Derived>` in its base list with `WeakRefCounted<Derived>` and recompile every translation unit that constructs or destroys it. `sizeof(Derived)` and `alignof(Derived)` stay the same (empty base), but the type's base list changes at the source level and the allocation size grows by `header_offset`; binaries compiled against the old header must not mix with the new one. All construction must be through scalar `new` / `make_intrusive`; any stack, placement, `make_shared` or derived `operator new` site must be changed first (`C6`). Call sites that only copy an `intrusive_ptr<Derived>` or call `make_intrusive<Derived>` do not change.

## 10. References

### 10.1 Code

- `src/base/core/sdk/vine/RefCounted.hpp` - the strong-only CRTP mixin, its in-object atomic counter and its ADL hidden friends.
- `src/base/core/sdk/vine/intrusive_ptr.hpp` - the owning pointer, the non-adding `(T*, false)` constructor and `make_intrusive`.
- `src/base/core/sdk/vine/Lease.hpp` - the liveness-only borrowed handle and `detail::LeaseCell<T>`.
- `tests/test_core/LeaseTest.cpp` - the existing liveness tests and their destructor-body ordering rule.
- `src/base/core/sdk/vine/Buffer.hpp`, `src/base/imaging/sdk/vine/imaging/Image.hpp` - examples of `RefCounted` objects whose large storage is already out of line.

### 10.2 Documents and ADRs

- `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` - the residency liveness decision and option E's rejection of a weak handle on every `RefCounted` type.
- `../decisions/ADR-2026-12-18-a-weak-reference-is-a-monitor-header-before-the-object.md` - this design's decision record and full options table.
- `../backlog/base-core.md` - implementation item `T1`.

### 10.3 External Sources

- boost-users 2008 thread "weak_ptr for intrusive_ptr": Alan M. Carroll's original monitor proposal (`https://listarchives.boost.org/boost-users/2008/08/39563.php`), Peter Dimov's reply on the last-release / lock race (`https://listarchives.boost.org/boost-users/2008/08/39569.php`) and Carroll's follow-up (`https://listarchives.boost.org/boost-users/2008/08/39576.php`).
- `std::shared_ptr` / `std::weak_ptr`'s control-block model (strong and weak counts in a block that outlives the object) and Rust's `Arc` / `Weak` layout (counters in an allocation header around the payload) as prior art for the split between payload lifetime and storage lifetime.
