# base/core reference counting and weak references: one monitor header before the object

> **Status**: current (implemented in `src/base/core/sdk/vine/RefCounted.hpp`; `test_core`, `test_graphics` and `test_vk` pass)
> **Last verified**: 2026-12-18
> **Scope**: the thread-safe reference-counting capability of `base/core`: the single `RefCounted<Derived>` mixin (an empty base whose strong and weak counts live in a co-allocated `detail::MonitorBlock` before the payload), the `weak_intrusive_ptr<T>` handle (`lock()`, `expired()`), and the migration of the five watched types (`Buffer`, `GeometryDescription`, `ShaderProgramDescription`, `Texture`, `RenderEngine`) from `LeaseCell`. `intrusive_ptr` and the public `Lease<T>` API stay as they are; the residency entries now hold `weak_intrusive_ptr`.
> **Sources**: `src/base/core/sdk/vine/RefCounted.hpp`, `src/base/core/sdk/vine/intrusive_ptr.hpp`, `src/base/core/sdk/vine/Lease.hpp`, `tests/test_core/WeakReferenceTest.cpp`

## 1. Overview

### 1.1 Problem and background

`RefCounted<Derived>` (`RefCounted.hpp`) used to keep one atomic strong count inside the object (`refs_`), paired with `intrusive_ptr<T>`, and the last `intrusive_ptr_release` deleted the object; an in-object counter cannot answer a weak handle. A thread that wants a non-owning reference had only `raw_ptr<T>` (a borrow with no validity answer) or `Lease<T>`. `Lease<T>` (`Lease.hpp`) answers one question - "is the owner still alive at this load?" - through an atomic pointer in a shared `detail::LeaseCell<T>`; its `get()` returns a `raw_ptr` and never extends a lifetime, so it cannot be upgraded to ownership.

The missing capability is a weak reference that supports an atomic **upgrade** from any thread: the handle does not keep the object alive, but `lock()` either returns an owning `intrusive_ptr<T>` that is guaranteed alive, or an empty pointer because the object was already destroyed. This is the shape `std::weak_ptr::lock()` has over a `std::shared_ptr` control block.

The obvious implementations fail on the one race that defines the problem (the 2008 boost-users thread, Peter Dimov's reply). A last strong release on thread A and `lock()` on thread B need a single linearization point: B gets either an owning reference that keeps the object alive, or null. A monitor that stores a target pointer and lets `lock()` read it and then `intrusive_ptr_add_ref(target)` lets A free the object between the load and the increment. A monitor whose destructor (or a member subobject's destructor) clears the target invalidates weak pointers too late: when the destructor has begun, the storage is about to be released and the clearing is not atomic with the strong count's `1 -> 0` transition. A `RefCounted` delete-on-zero could not host that point either: its counter lived inside the object, so the counter's storage disappeared with the object.

`RefCounted<Derived>` is its own ownership system rather than a `std::shared_ptr` counterpart, and its derived types are heap objects with ordinary bodies, so weak support is part of the mixin itself: one `RefCounted<Derived>` carries both counts in the co-allocated header and every reference-counted type can mint a weak handle. That removes the second mixin the tree briefly had (`WeakRefCounted`) and keeps one counting mechanism (compare Rust `Arc`, `std::make_shared`'s control block and C++/WinRT's default weak-reference support). `ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`'s rejection of a separately allocated per-type control block pointer still stands: this header is co-allocated with the payload, not a second block, and `Lease` is untouched.

### 1.2 Goals

- **Thread-safe upgrade**: `lock()` from any thread returns an `intrusive_ptr<T>` that keeps the target alive, or empty when the target is destroyed; safe against a concurrent last strong release (no use-after-free, no resurrection).
- **One mixin, one mechanism**: `RefCounted<Derived>` is the only reference-counted base; its strong and weak counts live in one `detail::MonitorBlock` co-allocated before the payload, so every reference-counted type supports `weakRef()` without a second mixin or a flag.
- **Strong path cost**: one relaxed atomic RMW per `intrusive_ptr` copy and one acq_rel RMW per release, with a compile-time header displacement and no stored block pointer; the last release adds one weak `fetch_sub` for the allocation token.
- **No allocation and no lock in `lock()`**: one relaxed load when the target is dead; one acquire CAS when it is alive.
- **No death callbacks**: the destruction path calls nothing, takes no lock and walks no list; weak handles observe expiry by asking (`lock()` / `expired()`), matching the no-callback rule recorded in `ADR-2026-12-10`.
- **Destruction unchanged**: the object's destructor runs on the thread of the last strong release even while weak handles exist; only storage reclamation waits for the last weak handle.
- **One allocation**: monitor and payload share the allocation made by `new`; no second heap block.
- **No data in the object**: the mixin is an empty base; `sizeof(Derived)` and `alignof(Derived)` match the same type without the mixin.

### 1.3 Non-goals

- No change to `intrusive_ptr<T>`, `Lease<T>`, `Object` or the ownership vocabulary's spellings (`intrusive_ptr`, `raw_ptr`, `std::shared_ptr<const T>`, `std::span`).
- No conversion to/from `std::weak_ptr`, and no weak base/derived casts: `weak_intrusive_ptr<T>` names the `RefCounted<Derived>` type that named the mixin (see `C7`).
- No death notification or observer list: a cache that needs "did it end?" at its own frame end polls `expired()` or keeps the public liveness-only `Lease` (`ADR-2026-12-10`).
- No array support, no placement or `make_shared` construction, no custom allocator hook.
- No lazy monitor allocation: every `RefCounted<Derived>` allocation carries the header whether or not a weak handle is ever made.
- No opt-out marker in this round: a measured hotspot can add one later (`9.2`).

### 1.4 One-paragraph conclusion

**Make `RefCounted<Derived>` the single reference-counted mixin: it is an empty base, and a `detail::MonitorBlock` (`strong`, `weak`, `payload`, `alignment`) is co-allocated immediately before the object by the mixin's class-scope `operator new`; `weak_intrusive_ptr<T>` holds the block pointer (8 bytes), and `lock()` performs one CAS on the block's `strong` count (0 -> empty; nonzero -> +1 and an `intrusive_ptr<T>` from `block->payload` adopting it); the last strong release destroys the payload in place and then drops the block's implicit weak count, and the last weak handle frees the allocation through the stored alignment. The strong path stays one atomic RMW, `sizeof(Derived)` is unchanged (the old in-object counter is gone), and `lock()` is allocation-free and lock-free; the block pointer in the handle keeps public headers with incomplete types compilable.**

## 2. Design Points

### 2.1 A monitor block is the control block, not a synchronization monitor (G1, G4, G12)

- **What it is**: "monitor" names the small reference-count block in the Boost `intrusive_monitor` sense. The internal type is `detail::MonitorBlock`; the public names are the mixin `RefCounted<Derived>` and the handle `weak_intrusive_ptr<T>` (counterpart of `intrusive_ptr<T>`), both declared in `src/base/core/sdk/vine/RefCounted.hpp`.
- **Why**: `RefCounted` is the existing name of the mixin and now states both capabilities; `weak_intrusive_ptr` names the handle the way `std::weak_ptr` and the 2008 Boost proposal use "weak"; and `detail` keeps `MonitorBlock` private so it never enters the public spelling. "Monitor" records the origin without claiming a mutex: the block contains no lock.
- **Boundary**: the block owns the two counts, the payload pointer and the allocation alignment - no callback, no list, no lock. Everything else stays on the payload object.

### 2.2 The count rule: two counters, one linearization point (G1, G4, G10)

| Operation | Effect | Memory order |
|---|---|---|
| adopt (`intrusive_ptr_add_ref`) | `strong += 1` | `relaxed` |
| release (`intrusive_ptr_release`) | `strong -= 1`; if it was 1, destroy the payload | `acq_rel` |
| weak mint / copy | `weak += 1` | `relaxed` |
| weak drop | `weak -= 1`; if it was 1, free the allocation | `acq_rel` |
| `lock()` | if `strong > 0`: `strong += 1` by CAS and return owning pointer, else empty | success `acquire`, failure `relaxed` |
| `expired()` | snapshot `strong == 0` | `relaxed` |
| allocation creation | `strong = 0`, `weak = 1`; store `payload = base + offset`, `alignment = alignof(Derived)` | before the payload constructor |

- **Last strong release**: `if (strong.fetch_sub(1, acq_rel) == 1) { destroy payload; if (weak.fetch_sub(1, acq_rel) == 1) free allocation; }`. Exactly one thread observes the `1 -> 0` transition and only that thread destroys the payload (`N5`).
- **Initial `strong = 0`** is the state `RefCounted` already starts in before the first `intrusive_ptr` adopts the object; `new` alone does not create a strong reference. **Initial `weak = 1`** is an implicit token held by the allocation, so a handle minted in the payload's constructor or destructor counts correctly, and the block survives the payload's destruction until the destructor finishes and the implicit token is dropped (`N1`, `N2`).
- **`weak` is the storage keeper**: `weak > 0` means the allocation and its counters remain valid; when it reaches 0 there is no handle and no implicit token left, so no one may read the block and the allocation is freed.
- **One rule, one storage layout**: the single `RefCounted` mixin applies the table through `MonitorBlock`'s atomics; there is no second in-object counter and no second counting implementation (`G1`).

### 2.3 Storage: a co-allocated header before the payload (G10, G14)

```
allocation  = matching ::operator new(header_offset + size)    // one block
base        = allocation start
MonitorBlock= base                                               // strong, weak, payload, alignment
padding     = align_up to alignof(Derived)                       // header_offset = round_up(sizeof(MonitorBlock), max(alignof(Derived), alignof(MonitorBlock)))
payload D*  = base + header_offset                               // what `new D` and intrusive_ptr<T> hold
```

- **`RefCounted<Derived>` is an empty base**. It has no members and provides class-scope `operator new` / `operator delete`, the hidden friends `intrusive_ptr_add_ref` / `intrusive_ptr_release`, `weakRef()` and `useCount()`. Because it is empty, `sizeof(Derived)`, `alignof(Derived)` and member layout are unchanged (empty-base optimisation); the object layout does not move, and the old in-object `refs_` counter is gone.
- **`operator new`** computes `header_offset = round_up(sizeof(detail::MonitorBlock), max(alignof(Derived), alignof(MonitorBlock)))` at compile time, allocates `header_offset + size` through the matching global allocation function (the `align_val_t` form when `alignof(Derived) > __STDCPP_DEFAULT_NEW_ALIGNMENT__`), placement-constructs `MonitorBlock` at the base, stores `payload` and `alignment`, and returns `base + header_offset` (the payload pointer).
- **`operator delete`** comes in the four C++17 forms (unsized, sized, aligned, sized aligned); each recovers the base by subtracting `header_offset` and frees through `detail::deallocateMonitorBlock` using the stored alignment. The compiler also calls it when `Derived`'s constructor throws; the payload was never constructed, so freeing the block is the whole cleanup. The array forms `operator new[]` and placement `operator new(size_t, void*)` are deleted: an array cannot be owned by one `intrusive_ptr`, and placement new would bypass the header.
- **Why the header is before the payload, not a member of `RefCounted`**: a member in a base is destroyed while `~Derived()` runs, but a weak handle must still read `strong` after destruction to answer `lock()` with empty. With the block outside the payload object's lifetime, `intrusive_ptr_release` runs `static_cast<Derived*>(p)->~Derived()` and only then drops the implicit weak token; the payload's lifetime ends inside the block's lifetime, and no `std::atomic` is ever accessed past its lifetime. A stored pointer field to a separate monitor is rejected because every strong operation would load it and chase it, and a second allocation would be paid by every object (`G10`, `G14`).
- **Why the block stores `payload` and `alignment`**: a `weak_intrusive_ptr` holds the block pointer, so its destructor, copy and `expired()` need no complete `T` and no `alignof(T)`; public headers that forward-declare `RenderEngine` (the three engine handles) still compile, and the allocation can be freed without instantiating `T`. The trade-off is a 24-byte header instead of 8 bytes (two counts, `void* payload`, `size_t alignment`); the strong path still uses a compile-time displacement and never touches these fields.
- **Boundary**: the header exists only for instances created by scalar `new` through this mixin (`C6`, `P1`); the block is not part of `Derived`'s members and does not depend on its destructor beyond the explicit call in the last release.

### 2.4 `lock()`: the linearization point (G4, G10)

```cpp
// block_ is the MonitorBlock pointer stored in the handle
std::uint32_t n = block_->strong.load(std::memory_order_relaxed);
for (;;) {
    if (n == 0)
        return intrusive_ptr<T>();                     // dead: nothing to acquire
    if (block_->strong.compare_exchange_weak(n, n + 1,
            std::memory_order_acquire, std::memory_order_relaxed))
        return intrusive_ptr<T>(static_cast<T*>(block_->payload), /*add_ref=*/false);  // adopts the +1
}
```

- **Why it is correct**: the successful CAS and the last release's `fetch_sub(1)` are operations in the same single modification order on `strong`. A CAS that succeeds reads `n > 0` and writes `n + 1`; if it were ordered after the `1 -> 0` decrement it would read 0 and fail, and 0 is absorbing because no operation ever increments from 0 (`lock()` refuses; `intrusive_ptr_add_ref` is only called by a holder of an existing strong reference). So a successful CAS is ordered before the decrement, that decrement sees a count above 1 and does not destroy, and the returned `intrusive_ptr` owns a real strong reference. A CAS that fails and reads 0 has observed the final state and returns empty.
- **Memory orders**: success is `acquire` so the new owner sees writes published before the count it read (the releasing side's `acq_rel` release chain); failure is `relaxed`, because the retry only needs the updated value; the initial load is `relaxed`, because only a 0 ends the loop without a successful CAS. `expired()` is `strong.load(relaxed) == 0`.
- **Performance**: dead path is one relaxed load and no write; live path is one successful CAS; under contention the CAS retries without allocating or blocking. No lock, no callback, no allocation.
- **Boundary**: the returned `intrusive_ptr<T>(px_, false)` adopts the incremented count without another RMW; its later release uses the ordinary `intrusive_ptr_release` path. The handle exposes no `get()`/`operator->`, so a raw pointer to the payload never escapes.

### 2.5 Exit: destroy the payload, then release storage (G10, G11)

- **The release body** (the only place the payload is destroyed):

```cpp
if (block->strong.fetch_sub(1, std::memory_order_acq_rel) != 1)
    return;
std::destroy_at(const_cast<Derived*>(self));        // payload lifetime ends here
if (block->weak.fetch_sub(1, std::memory_order_acq_rel) == 1)
    detail::deallocateMonitorBlock(block);          // monitor block and payload bytes
```

- **Destruction semantics unchanged**: the payload's destructor runs exactly once, on the thread that dropped the last strong reference, and does not wait for weak handles. Weak handles only delay the return of the allocation bytes: while any handle exists `weak > 1`, so the implicit token is consumed by the last release and the last handle drop later frees the block.
- **No callback**: nothing is notified, no list is walked, no lock is taken and no allocation happens on this path; `ADR-2026-12-10`'s no-callback rule is kept, so a destructor cannot re-enter a cache lock from here. Weak handles that outlive destruction observe empty on their next `lock()` after one relaxed load.
- **Weak drop** is `if (weak.fetch_sub(1, acq_rel) == 1) free allocation`; **weak copy** is `weak.fetch_add(1, relaxed)`.
- **Constructor throw**: `Derived`'s constructor throwing after `operator new` returned invokes the matching `operator delete`, which frees the block; no payload destructor runs. `MonitorBlock` is trivially destructible (two atomics, a pointer and a size), so no destructor call is owed before the deallocation.

### 2.6 The weak handle contract (G4, G6)

- **`weak_intrusive_ptr<T>` is a small value**: one `detail::MonitorBlock*` (8 bytes; null or the block at the allocation's base). It is constructed from `const intrusive_ptr<T>&` (increments `weak`; the owner must be live and not concurrently mutated), by copying/moving another handle, or empty (`nullptr`/default). It has `reset()`, `swap()`, `lock()`, `expired()`; destructor and assignment drop the count. It has **no `get()`, no dereference, no release**, so the only path to the object is `lock()` returning an owning pointer (`R8`).
- **`expired()`** is a snapshot: `strong == 0` read with one relaxed load. A `true` answer is final (0 is absorbing); a `false` answer does not pin the object and may become `true` immediately after; callers that need to use the object call `lock()` at the decision point.
- **Minting from the object**: `RefCounted<Derived>::weakRef()` returns `weak_intrusive_ptr<Derived>` (non-const) or `weak_intrusive_ptr<const Derived>` (const). It is valid from any member, including the destructor body: the implicit weak token is still held until `~Derived()` returns, and `lock()` in that window returns empty because `strong` is already 0 when the last release destroys.
- **Thread rules**: the atomics make separate weak handles safe to copy, drop, `lock()` and `expired()` on different threads concurrently. A single `weak_intrusive_ptr` object is not an atomic value: concurrent mutation of the same handle object needs external synchronisation, the same rule `std::weak_ptr` states. `intrusive_ptr` objects keep their existing rule.
- **Types**: `T` must be the type whose `RefCounted<Derived>` base supplied the allocation, optionally cv-qualified; `weak_intrusive_ptr<Base>` cannot be created from a derived handle and there is no converting constructor between weak handles of different types. The handle itself stores the block pointer, so a member declaration or destructor of `weak_intrusive_ptr<T>` works with an incomplete `T` (the three engine handles rely on this); `weakRef()`, construction from `intrusive_ptr<T>` and `lock()`'s returned `intrusive_ptr<T>` are used where `T` is complete. No raw-pointer constructor exists: minting happens through `intrusive_ptr<T>` or `weakRef()`.

### 2.7 One mixin for every reference-counted object (G1, G6, G10, G14)

- **Why one mixin**: `RefCounted<Derived>` is a self-contained ownership system, not a `std::shared_ptr` counterpart, and its derived types are heap objects; weak support therefore belongs on the one mixin rather than on a second opt-in base. Every `RefCounted` type can mint `weakRef()`, and `intrusive_ptr<T>` / `make_intrusive<T>` work with no call-site change (`R5`).
- **Industry prior art**: Rust's `Arc`/`Rc` always carry a weak count in an allocation header around the payload; `std::shared_ptr`/`std::make_shared` always has strong and weak counts in its control block; C++/WinRT's intrusive `winrt::implements` provides weak reference support automatically (`winrt::no_weak_ref` is the opt-out). Opt-in weak capabilities exist too (WebKit/Chromium `WeakPtrFactory`, Boost `intrusive_ref_counter`, LLVM `ThreadSafeRefCounted`, Pixar USD `TfBase`); the merged design follows the always-weak family, which matches this repository's premise that `RefCounted` types are non-trivial heap objects.
- **What the merge costs**: every `RefCounted` allocation grows by `header_offset` (24 bytes on x86-64 rounded to the payload alignment; the old 8-byte in-object `refs_` is removed, so a small type can trade 8 object bytes for 24-32 allocation bytes); every last strong release adds one `weak.fetch_sub(acq_rel)`; every `RefCounted<Derived>` type accepts the construction contract `C6` (scalar `new` / `make_intrusive` only) and exposes `weakRef()`.
- **Why not `RefCounted<Derived, bool>`**: a template flag would spread a storage choice through every conditional member of one template and hide the contract behind a default argument; the unified mixin has one layout and one contract for every type.
- **Migrated consumers**: `Buffer<T>` (core) and `GeometryDescription`, `ShaderProgramDescription`, `Texture`, `RenderEngine` (graphics) still have no `lease_cell_` member or `lease()` method; `weakRef()` is inherited from `RefCounted`. `Lease<T>` remains a public liveness-only primitive in `base/core` (`Lease.hpp`, `LeaseTest.cpp`), but `src/` has no `LeaseCell` owner left (`check_lease_announcement.py` reports 0 owners). `StreamEntry::sourceIsStale()` and the engine handles lock before reading.

### 2.8 Relationship to `Lease` and the ownership vocabulary (G1, G4, G6)

- **`Lease<T>` answers liveness only** and is deliberately not upgradeable: no strong count, a shared `detail::LeaseCell<T>` allocated per watched value, and `get()` answers "alive at this load" for a `raw_ptr`. `weak_intrusive_ptr<T>` answers "can I acquire ownership?" and keeps the allocation while a handle exists. The five watched types and the residency tables moved to `weak_intrusive_ptr` (`weakRef()`, `expired()`, `lock()`); `Lease` stays public for non-refcounted or pure-liveness consumers and is unchanged (`Lease.hpp`). The destructor-announcement placement gate `check_lease_announcement.py` now finds 0 owners in `src/`.
- **Vocabulary**: the four ownership/borrow spellings (`intrusive_ptr`, `raw_ptr`, `std::shared_ptr<const T>`, `std::span`) stay; `weak_intrusive_ptr<T>` is added as the one weak spelling for `RefCounted` objects, named beside `intrusive_ptr<T>` (`G6`). `Signal`'s and appfw's `std::weak_ptr` lists belong to `std::shared_ptr`-owned state (`Signal.hpp`) and are not migrated here (`G5`).

### 2.9 Performance budget the implementation must measure (G10)

Implemented costs (to be re-measured when a hot path appears; the structure guarantees the atomic count below):

- strong copy: one relaxed `fetch_add` on `strong` (one `lock xadd` on x86-64); no extra load because the header displacement is a compile-time constant; no second allocation;
- last strong release: one `acq_rel` `fetch_sub` on `strong`, then one `acq_rel` `fetch_sub` on `weak` (also when no weak handle was ever made: `weak` starts at 1);
- live `lock()`: one successfully acquired CAS (`acquire`) and one load of `block->payload`; dead `lock()`: one relaxed load with no write;
- handle copy/drop: one `relaxed` / one `acq_rel` RMW on `weak`; no complete-type load;
- `expired()`: one relaxed load;
- allocation size: `sizeof(MonitorBlock)` (24 bytes on x86-64: two counters, `void* payload`, `std::size_t alignment`) rounded up to the payload/block alignment; `sizeof(Derived)` equals the type without the mixin (the old 8-byte in-object `refs_` is removed); the five migrated types also dropped their `shared_ptr<LeaseCell>` (16 bytes) and the per-value `LeaseCell` allocation;
- no mutex, no allocation and no callback in any of the operations above.

### 2.10 Allocation contract and construction (G4, G10, G11)

- **What stays legal**: scalar `new Derived(...)` and `make_intrusive<Derived>(...)`; they call the mixin's class-scope `operator new`, which attaches the header. `RefCounted<Derived>` defines class-scope `operator new` (normal and aligned), the four `operator delete` forms (`operator delete` is implicitly static) and deletes `operator new[]` and placement `operator new(size_t, void*)`.
- **What is refused or forbidden**: placement `new (p) Derived`, nothrow `new(std::nothrow)` and array `new Derived[n]` fail to match the mixin's overload set at compile time; `std::make_shared` / `std::allocate_shared` placement-new the payload into their own allocation and bypass the class allocation function, so they are forbidden for these types (`C6`); a class that declares its own `operator new` / `operator delete` hides the mixin's and is forbidden for a reference-counted object; a stack or member object has no monitor header and must never be adopted by `intrusive_ptr` or asked for `weakRef()` / `useCount()`.
- **Destructor access**: the last release calls `static_cast<Derived*>(p)->~Derived()`, so `~Derived` must be accessible from the mixin, the same requirement the old delete-on-zero had. `~RefCounted()` is protected defaulted; copy and move are deleted.
- **Count width**: `strong` and `weak` are `std::atomic<std::uint32_t>`; reaching `UINT32_MAX` is outside the contract (`C8`). `useCount()` returns `unsigned long` by casting.

### 2.11 Limits the design keeps explicit (G4, G11)

- **No death notification**: there is no `onExpire` callback and no list; a consumer that must react at the instant of death without polling is outside this design (a separate mechanism, reopen question in `9.2`).
- **`expired()` is not a reservation**: only `lock()` acquires ownership; a `false` from `expired()` says nothing about the next instruction.
- **Post-destruction storage**: the payload's destructor has released what it owns, but the payload's bytes (including inline data) stay allocated until the last weak handle drops. Large payloads should keep big buffers out of line (as `Buffer.hpp` and `Image.hpp` already do via their own heap storage) or use `Lease` if only liveness is needed.
- **Lifetime safety is not data-race safety**: a successful `lock()` keeps the object alive; concurrent calls into its methods still need the object's own synchronisation, exactly as with `intrusive_ptr`.
- **Public liveness primitive**: `Lease<T>` remains unchanged for callers that need only an expiry probe and do not want a strong count; the migrated five types use `weak_intrusive_ptr` instead.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | `RefCounted<Derived>` mixin and allocation protocol | Empty base giving the hidden ADL ref functions, class-scope `operator new`/`operator delete` that co-allocate the monitor header, `weakRef()` and `useCount()` | implemented |
| F2 | `detail::MonitorBlock` protocol | Two atomic 32-bit counters plus `payload`/`alignment`, with `strong = 0`, `weak = 1` at creation and the transitions of `2.2` | implemented |
| F3 | `weak_intrusive_ptr<T>` handle | Block-pointer value handle with `lock()`, `expired()`, copy/move/drop and no raw pointer access | implemented |
| F4 | Destruction and reclamation | Payload destroyed at the strong `1 -> 0` transition before the implicit weak token is dropped; allocation freed at weak `1 -> 0` through the stored alignment | implemented |
| F5 | Thread safety and ordering | Lock-free `lock()` racing the last release; memory orders as in `2.4` and `2.5` | implemented |

### 3.2 F1 `RefCounted<Derived>` mixin and allocation protocol

- **Behaviour**: derives nothing; empty base with a protected defaulted destructor, deleted copy/move, class-scope `operator new`/`operator delete` (unsized, sized, aligned, sized aligned; array and placement forms deleted), hidden friends `intrusive_ptr_add_ref` / `intrusive_ptr_release`, `weakRef()` (non-const and const) and `useCount()`. The allocation function reserves `header_offset + size` bytes, constructs `detail::MonitorBlock` with `strong = 0`, `weak = 1`, `payload = base + header_offset` and `alignment = alignof(Derived)`, and returns the payload; the deallocation functions subtract the offset and free through the stored alignment. `sizeof(Derived)` and `alignof(Derived)` are unchanged (empty base).
- **Constraints**: `C1`, `C6`, `C7`, `C8`.
- **Requirements**: `R5`, `R6`, `R7`.
- **Acceptance**: `T4`, `T6`, `T7`.
- **Caveats**: `N1`, `N6`, `P1`, `P2`, `P7`, `P8`.

### 3.3 F2 `detail::MonitorBlock` count protocol

- **Behaviour**: `MonitorBlock` holds `std::atomic<std::uint32_t> strong{0}`, `weak{1}`, `void* payload` and `std::size_t alignment`. `intrusive_ptr_add_ref` is `strong.fetch_add(1, relaxed)`; `intrusive_ptr_release` is the body of `2.5`; weak mint/copy is `weak.fetch_add(1, relaxed)`; weak drop is `weak.fetch_sub(1, acq_rel)` with `detail::deallocateMonitorBlock` on old value 1. The block is placed in the allocation header by `F1`'s `operator new`, never in `Derived`.
- **Constraints**: `C1`, `C2`, `C3`, `C8`.
- **Requirements**: `R1`, `R2`.
- **Acceptance**: `T1`, `T3`, `T8`.
- **Caveats**: `N2`, `N4`, `N5`, `P6`, `P9`.

### 3.4 F3 `weak_intrusive_ptr<T>` handle

- **Behaviour**: one `detail::MonitorBlock*`; constructors from `const intrusive_ptr<T>&`, from another weak handle, default and `nullptr`; copy/move/assign with `noexcept`; `reset()`/`swap()`; `lock()` as in `2.4`; `expired()` as in `2.6`; destructor drops `weak`. No `get()`, `operator*`, `operator->` or `release()`. Handles of different `T` do not convert. Copies of one handle are independent; separate handles may be used on different threads.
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
| `RefCounted<Derived>` | the single CRTP mixin; empty base; co-allocated `MonitorBlock` with strong and weak counts; class-scope allocation functions; protected destructor; hidden ADL friends; `weakRef()`, `useCount()` | `src/base/core/sdk/vine/RefCounted.hpp` |
| `intrusive_ptr<T>` | single owning pointer calling `intrusive_ptr_add_ref(T*)` / `intrusive_ptr_release(T*)`; adopts a raw pointer by adding a reference; has a non-adding constructor `(T*, false)` used by `lock()` | `src/base/core/sdk/vine/intrusive_ptr.hpp` |
| `intrusive_ptr_add_ref` | ADL hook that increments the strong count; a hidden friend of the mixin | same |
| `intrusive_ptr_release` | ADL hook that decrements the strong count and destroys on the last one | same |
| `make_intrusive` | `new T(args...)` plus first `intrusive_ptr` adoption; works unchanged for a `RefCounted<T>` type | same |
| `Lease<T>` | liveness-only borrowed handle over `detail::LeaseCell<T>`; no upgrade and no strong count | `src/base/core/sdk/vine/Lease.hpp` |

### 4.2 Public surface (implemented)

| Interface | Contract | Notes |
|---|---|---|
| `RefCounted<Derived>` | the single reference-counted base; empty; class-scope allocation functions; hidden ADL ref friends; `weakRef()`, `useCount()` | `src/base/core/sdk/vine/RefCounted.hpp` |
| `weak_intrusive_ptr<T>` | the weak handle: construct from `intrusive_ptr<T>` or a weak handle; `lock()`, `expired()`, `reset()`, `swap()`; no raw pointer escape | `RefCounted.hpp`; holds a `detail::MonitorBlock*` |
| `detail::MonitorBlock` | internal header block: `strong`, `weak`, `payload`, `alignment` | not public; defined in `RefCounted.hpp`; 24 bytes on x86-64 |

The declarations (the header also documents the contracts of `2.2`-`2.7`):

```cpp
// src/base/core/sdk/vine/RefCounted.hpp

template <typename Derived>
class RefCounted {
  public:
    RefCounted() noexcept = default;
    RefCounted(const RefCounted&) = delete;
    RefCounted& operator=(const RefCounted&) = delete;

    [[nodiscard]] weak_intrusive_ptr<Derived>       weakRef() noexcept;
    [[nodiscard]] weak_intrusive_ptr<const Derived> weakRef() const noexcept;
    unsigned long                                   useCount() const noexcept;

    static void* operator new(std::size_t size);
    static void* operator new(std::size_t size, std::align_val_t align);
    void operator delete(void* p) noexcept;
    void operator delete(void* p, std::size_t size) noexcept;
    void operator delete(void* p, std::align_val_t align) noexcept;
    void operator delete(void* p, std::size_t size, std::align_val_t align) noexcept;
    static void* operator new[](std::size_t) = delete;
    static void* operator new(std::size_t, void*) = delete;

    // hidden friends, the ADL protocol of intrusive_ptr:
    //   intrusive_ptr_add_ref(const RefCounted*) noexcept
    //   intrusive_ptr_release(const RefCounted*) noexcept

  protected:
    ~RefCounted() = default;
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
    bool                           expired() const noexcept;
    void reset() noexcept;
    void swap(weak_intrusive_ptr& other) noexcept;
};
```

### 4.3 Build contract

Compiling the merged header into `vn::Core` requires no build-file change (the separate weak-reference header was removed in the same batch). Every graphics type deriving `RefCounted` moved its layout and public surface (`weakRef()` is now inherited), so the graphics backend contract surface moved: `VN_RENDER_BACKEND_ABI_VERSION` was bumped from 30u to 31u and `scripts/backend_abi_baseline.txt` gained the matching line. The five watched types keep their monitor-header layout and move their base name from `WeakRefCounted` to `RefCounted`.

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

| # | Constraint |
|---|---|
| C1 | `MonitorBlock` lives in the allocation header, never in a `Derived` member or base subobject, and its lifetime strictly contains the payload's; `strong` counts strong owners, `weak` counts storage keepers (weak handles plus one implicit token), `payload` names the payload address while `strong > 0`, and `alignment` is the payload alignment used to free the allocation. |
| C2 | Initial counts are `strong = 0`, `weak = 1`, with `payload` and `alignment` set before the payload constructor. Only a `strong` `1 -> 0` transition destroys the payload, exactly once, on the thread that performs it; only a `weak` `1 -> 0` transition frees the allocation. |
| C3 | `lock()` increments `strong` only by compare-exchange from a non-zero value; no operation increments `strong` from 0 (`0` is absorbing: no resurrection). |
| C4 | Weak minting requires a live strong reference or a call from within the object's lifetime (`weakRef()`); dropping a weak handle is valid from any thread. Separate handle objects are thread-safe; concurrent access to the same handle object needs external synchronisation. |
| C5 | The destruction path calls nothing: no callback, no lock, no allocation, no list walk; it runs `~Derived()` and decrements `weak`. |
| C6 | `RefCounted<Derived>` objects that are adopted by an `intrusive_ptr` or hand out a weak handle are constructed only by scalar `new` / `make_intrusive` through the mixin's class-scope `operator new`. Stack, member, placement, nothrow and array `new`, `std::make_shared`, `std::allocate_shared` and a derived class's own `operator new` / `operator delete` are forbidden for such objects; the mixin deletes `operator new[]` and placement `operator new(size_t, void*)`. |
| C7 | A type inherits `RefCounted<Derived>` directly; a further-derived class keeps `Derived` at offset zero (first non-virtual base) and its alignment no greater than `alignof(Derived)`. `weak_intrusive_ptr<T>` accepts only `T` = that `Derived`, optionally cv-qualified, and no converting constructor exists between different `T`. |
| C8 | `strong` and `weak` are 32-bit atomics; overflow is outside the contract. `sizeof(Derived)` and `alignof(Derived)` equal the type without the mixin (empty base); the allocation grows by `header_offset` (round-up of `sizeof(MonitorBlock)` = 24 bytes to the payload alignment). |
| C9 | `[[nodiscard]]` marks only operations whose result is a handle that would be dropped if ignored (`lock()`, `weakRef()`); pure queries and internal helpers (`expired()`, `useCount()`, `monitorOffset()`, `monitorOf()`, `allocate()`) carry none. Callers must keep the result of `lock()` and `weakRef()` or explicitly use `expired()`; ignoring a handle's result drops it immediately. |

### 5.2 Requirements

| # | Requirement |
|---|---|
| R1 | `lock()` races safely with the last strong release from any thread: the result is either empty or an `intrusive_ptr<T>` that keeps the payload alive; never a dangling pointer and never a resurrected object. |
| R2 | `lock()` allocates nothing and takes no lock; the dead path is one relaxed load; the live path is one acquire CAS; `expired()` is one relaxed load. |
| R3 | Strong operations remain one atomic RMW each (`relaxed` add, `acq_rel` release); no strong operation loads a stored block pointer. |
| R4 | The payload destructor runs at the last strong release even while weak handles exist; the allocation is reclaimed only at the last weak drop; ASan/LSan find no leak and no use-after-free. |
| R5 | `intrusive_ptr<T>` and `make_intrusive<T>` work unchanged for a `RefCounted<T>` type through the ADL contract. |
| R6 | Allocation, constructor-throw cleanup, over-aligned types and aligned deallocation all use matching global allocation functions; no wrong-size or wrong-alignment free. |
| R7 | `RefCounted<Derived>` adds no data to `Derived`; `sizeof` and `alignof` equal the type without the mixin, and `useCount()` reports the strong count. |
| R8 | No raw pointer escape: the handle exposes no `get()`, dereference or release; the object is reachable only through `lock()`. |

### 5.3 Invariants

| # | Invariant |
|---|---|
| N1 | The monitor block is alive from before `Derived`'s constructor runs until after the last weak handle is dropped; the payload's lifetime is a strict interval inside the block's lifetime. |
| N2 | `weak >= 1` from allocation until the payload has finished destruction; afterwards `weak` equals the number of live weak handles. |
| N3 | A successful `lock()` means the payload was alive at the CAS and stays alive while the returned `intrusive_ptr` exists. |
| N4 | Once `strong` reads 0 it can never become non-zero again. |
| N5 | At most one thread observes the `strong` `1 -> 0` transition, and only that thread destroys the payload. |
| N6 | For a `RefCounted<Derived>` type, the hidden ADL functions are found along that type's base chain and give `intrusive_ptr<T>` the strong-count contract of `2.2`. |

## 6. Caveats and Traps

### 6.1 Failure modes and their preventions

| # | Trap | How it fails | How to detect | How to prevent |
|---|---|---|---|---|
| P1 | Constructing a `RefCounted` type off-heap or through `make_shared` / placement new | No monitor header precedes the payload; the first ref operation reads or writes unrelated bytes (heap corruption, undefined behaviour) | ASan/TSan fault at the first ref operation; review of construction sites | `C6`; deleted array and placement operators; only `new` / `make_intrusive` in the code and tests |
| P2 | A `RefCounted` type also declares its own `operator new` / `operator delete` | Hides the mixin's allocation functions; `new` allocates no header while the hidden friends read one | Link-time oddities or a heap-boundary failure; review of the class declaration | `C6`; the mixin's header comment names the prohibition; construction tests |
| P3 | Minting a weak handle from an unowned heap object or a raw pointer | No compile-time path exists; if an object is never adopted, `strong == 0`, so `lock()` is always empty and an abandoned handle keeps the header alive | `lock()` returns empty unexpectedly; allocation counter | `C4`; no raw-pointer constructor; mint only from `intrusive_ptr<T>` or `weakRef()` |
| P4 | Treating `expired() == false` as a reservation | The last strong reference can drop immediately after; a raw pointer kept beside the check races | TSan/ASan stress failures; review of call sites | Document the snapshot rule (`2.6`); always call `lock()` before using the object |
| P5 | Retaining a weak handle to a payload with large inline data | Destructor has run, but the payload's bytes stay allocated until the last weak handle drops | Heap profile; allocation-counter test | Keep large buffers out of line (as `Buffer.hpp` / `Image.hpp` do) or use the public liveness-only `Lease`/`expired()` probe when only liveness is needed (`2.11`) |
| P6 | Lock contention on a very hot object | Successful CAS retries on contention; repeated `lock()`s write the same cache line | Profile shows retries; CPU burn on the shared count | Use `lock()` only at decision points and `expired()` for read-only checks; do not add more locking inside |
| P7 | A further-derived class moves `RefCounted<Derived>`'s `Derived` off offset zero or raises alignment above `alignof(Derived)` | The compile-time header displacement taken from the mixin's `Derived*` no longer matches the payload address returned by `operator new` | Heap corruption or misalignment caught by ASan/UBSan; review of the inheritance | `C7`: keep the mixin's type as the first non-virtual base and do not over-align derived types |
| P8 | `~Derived` inaccessible to the mixin | The explicit `~Derived()` call does not compile when the release path is instantiated | Compile error at `intrusive_ptr` release instantiation | Keep `~Derived` public, the same requirement the old delete-on-zero had |
| P9 | 32-bit count overflow | Counters wrap; premature destruction or free | Impractical to hit; debug-only assertion is possible | `C8` (out of contract); do not add a branch to the strong path for it |
| P10 | Destroying the payload manually while a strong reference exists | Violates death's single owner; a live `intrusive_ptr` later touches a destroyed payload | ASan/TSan on a test that breaks the contract | `C2`: only `intrusive_ptr_release` may destroy; never call `~Derived()` on a live object |

## 7. Rejected Options

### 7.1 Rejected alternatives

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Keep a second opt-in `WeakRefCounted<Derived>` mixin and leave `RefCounted` strong-only | Two mixins split one ownership concept (`G1`), make the storage layout a per-type choice (`G6`) and rely on cost splitting (`G14`); this repository's `RefCounted` types are non-trivial heap objects, so the always-weak model (Rust `Arc`, `std::make_shared`, C++/WinRT) fits and is what the chosen design implements | `../decisions/ADR-2026-12-18-a-weak-reference-is-a-monitor-header-before-the-object.md` |
| D2 | Move the strong count into a separately allocated control block (`std::shared_ptr` model) | Every strong copy chases a stored pointer and touches a second cache line; adds a second allocation (`G10`) | same |
| D3 | Two counters as members of `RefCounted`, with split destroy/deallocate | Counters' lifetime ends with `~Derived()` while `lock()` must read them afterwards (UB); grows the payload layout; still needs custom deallocation (`G1`, `G10`) | same |
| D4 | Allocate the monitor lazily on the first weak handle with a pointer member in the object | Adds a pointer member to every object (layout/ABI, decided by cost - `G14`); allocation on the weak path; atomic lazy-init protocol (`G10`) | same |
| D5 | Extend `Lease<T>` with an upgrade hook instead of a new handle | `Lease` has no strong count and its cell is per watched value; sharing one count with `RefCounted` would update a second counter on every strong op, and tables would pay for a capability they do not need (`G1`, `G14`) | same |
| D6 | Keep the strong count in the object and guard `lock()` with a mutex, pin count or hazard pointer | `lock()` adds two atomics or blocks; a preempted locker can block the last release (deadlock risk) (`G10`, `G11`) | same |
| D7 | Use `std::shared_ptr` / `std::weak_ptr` for the types that need weak | Changes the ownership vocabulary for these types, adds a control block per object, and leaves the existing intrusive ownership split (`G6`) | same |
| D8 | Parameterise `RefCounted<Derived, bool Weak>` | Folds an allocation protocol into the strong-only template every type uses and hides the contract behind a default argument (`G7`) | same |
| D9 | A `make_weak<T>()` factory that placement-news into a header allocation instead of class-scope `operator new` | Plain `new T` would silently bypass the header and create a corruption path; the class-scope operator makes the ordinary construction route correct (`G11`) | same |
| D10 | Store `T*` in the weak handle and only the two counters in the block | A `weak_intrusive_ptr<T>` member in a header that forward-declares `T` (the three engine handles) would instantiate a destructor needing `alignof(T)` and the allocation alignment to free; storing the block pointer with `payload`/`alignment` keeps the handle 8 bytes and lets incomplete-type members compile (`G4`, `G10`) | same |
| D11 | Put the mixin and `weak_intrusive_ptr` in separate public headers | The mixin's `weakRef()` constructs the handle and the handle's `monitorOf()` requires `RefCounted<U>`; splitting needs a shared detail header (or a circular include) and makes every consumer include both; one feature header (`RefCounted.hpp`) keeps the mechanism together (`G1`, `G8`) | same |

## 8. Tests and Acceptance

### 8.1 Acceptance matrix

The suite is `tests/test_core/WeakReferenceTest.cpp`; `test_core` passes.

| # | Criterion | Test case or command |
|---|---|---|
| T1 | A live weak handle's `lock()` returns the same object and keeps it alive until dropped; after the last strong release `lock()` returns empty; default and `nullptr` handles are empty | `WeakReferenceTest.LockAcquiresWhileAliveAndAnswersNullAfterDeath`, `WeakReferenceTest.ADefaultWeakHandleIsEmpty` |
| T2 | A thread dropping the last strong reference while another calls `lock()`: every result is either empty or an object whose sentinel fields are intact; repeated under stress | `WeakReferenceTest.LockRacesWithTheLastReleaseAndNeverYieldsZombie` |
| T3 | Once `lock()` or `expired()` observes dead (`strong == 0`), no later `lock()` succeeds and the count never returns to nonzero | `WeakReferenceTest.DeadIsAbsorbing` |
| T4 | The payload destructor runs at the last strong release while weak handles still exist; the allocation is freed only when the last weak handle is dropped | `WeakReferenceTest.TheDestructorRunsBeforeWeakHandlesAreDropped`, `WeakReferenceTest.TheAllocationIsFreedAtTheLastWeakDrop` |
| T5 | Copies of one weak handle plus separately copied handles are copied, locked and dropped on many threads; counts return to zero | `WeakReferenceTest.SeparateHandlesAreSafeAcrossThreads` |
| T6 | An over-aligned type (`alignas(64)`) and a throwing constructor free the exact allocation; array and placement `new` are deleted in the mixin | `WeakReferenceTest.OverAlignedAndThrowingConstructionFreeCorrectly` |
| T7 | `sizeof` and `alignof` of a `RefCounted` type match the type without the base; `useCount()` reads the strong count | `WeakReferenceTest.TheMixinAddsNoObjectBytes` with static_asserts |
| T8 | Memory ordering: writes made before a strong release are visible through a successful `lock()` | `WeakReferenceTest.ALockedObjectSeesWritesPublishedBeforeTheRelease` |
| T9 | A weak handle minted from the destructor body answers empty on `lock()` and does not keep the payload alive | `WeakReferenceTest.WeakFromDestructorAnswersEmpty` |
| T10 | No payload survives after every weak handle drops; destructor path calls no callback and takes no lock | `WeakReferenceTest.NoAllocationSurvivesTheLastWeakDrop`, `test_core` under ASan/TSan in build variants |
| T11 | A further-derived class and a secondary `RefCounted` base still resolve the monitor header from the mixin subobject and destroy through the virtual destructor | `WeakReferenceTest.ADerivedClassSharesTheBaseMixinHeader`, `WeakReferenceTest.ASecondaryRefCountedBaseFindsTheHeaderThroughTheMixin` |

## 9. Status and Evolution

### 9.1 Current Status

Implemented in `src/base/core/sdk/vine/RefCounted.hpp` and `tests/test_core/WeakReferenceTest.cpp`; `test_core`, `test_graphics` and `test_vk` pass. `RefCounted<Derived>` is now the single reference-counted mixin for all 26 derived types: its strong and weak counts live in the co-allocated `detail::MonitorBlock`, `weakRef()` and `useCount()` are inherited, and `weak_intrusive_ptr<T>` provides `lock()`/`expired()`. The five watched types (`Buffer`, `GeometryDescription`, `ShaderProgramDescription`, `Texture`, `RenderEngine`) still hold `weak_intrusive_ptr` in the residency entries and engine handles; `src/` has no `LeaseCell` owner left. `intrusive_ptr` and the public `Lease` API are unchanged.

### 9.2 Known Gaps and Backlog

- No open backlog item for this capability; the implementation replaced `../backlog/base-core.md` `T1`.
- Reopen if a consumer needs death notification at the instant of death (this design deliberately has no callback), weak casts between types (this design binds `T` to the allocated type), or a measured hot path shows the 24-byte header costs more than a separately allocated control block (then re-price `D2` or add a marker opt-out in the C++/WinRT `no_weak_ref` style rather than a second mixin).

### 9.3 Compatibility and Migration

- `RefCounted` is no longer the 8-byte in-object counter: every `RefCounted`-derived type changed layout (empty base plus the allocation header) and gained `weakRef()`, so all SDK consumers must be rebuilt; `VN_RENDER_BACKEND_ABI_VERSION` moved from 30u to 31u. The five watched types changed their base name from `WeakRefCounted` to `RefCounted`, removed `lease_cell_`/`lease()` earlier, and expose the inherited `weakRef()`.
- New types simply derive `RefCounted<Derived>` and construct through scalar `new` / `make_intrusive` (`C6`); a type with an existing `RefCounted` base needs no call-site change beyond a rebuild. Include `RefCounted.hpp` for `weak_intrusive_ptr`; the old weak-reference header is gone.

## 10. References

### 10.1 Code

- `src/base/core/sdk/vine/RefCounted.hpp` - `RefCounted<Derived>`, `weak_intrusive_ptr<T>` and `detail::MonitorBlock`.
- `src/base/core/sdk/vine/intrusive_ptr.hpp` - the owning pointer, the non-adding `(T*, false)` constructor and `make_intrusive`.
- `src/base/core/sdk/vine/Lease.hpp` - the liveness-only borrowed handle and `detail::LeaseCell<T>`.
- `tests/test_core/WeakReferenceTest.cpp` - the weak-reference protocol, lifetime, thread, alignment and ordering tests.
- `tests/test_core/LeaseTest.cpp` - the existing liveness tests and their destructor-body ordering rule.
- `src/base/core/sdk/vine/Buffer.hpp`, `src/viz/graphics/sdk/vine/graphics/Geometry.hpp`, `ShaderProgram.hpp`, `Texture.hpp`, `RenderEngine.hpp` - the migrated watched types.

### 10.2 Documents and ADRs

- `../decisions/ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` - the residency liveness decision and option E's rejection of a weak handle on every `RefCounted` type.
- `../decisions/ADR-2026-12-18-a-weak-reference-is-a-monitor-header-before-the-object.md` - this design's decision record, full options table and the two 2026-12-18 corrections (block-pointer storage and the unified mixin).

### 10.3 External Sources

- boost-users 2008 thread "weak_ptr for intrusive_ptr": Alan M. Carroll's original monitor proposal (`https://listarchives.boost.org/boost-users/2008/08/39563.php`), Peter Dimov's reply on the last-release / lock race (`https://listarchives.boost.org/boost-users/2008/08/39569.php`) and Carroll's follow-up (`https://listarchives.boost.org/boost-users/2008/08/39576.php`).
- `std::shared_ptr` / `std::weak_ptr`'s control-block model (strong and weak counts in a block that outlives the object) and Rust's `Arc` / `Weak` layout (counters in an allocation header around the payload) as prior art for the split between payload lifetime and storage lifetime.
- Rust `Arc` (always-present weak count), `std::make_shared` (always strong and weak counts) and C++/WinRT `winrt::implements` (weak support by default, `winrt::no_weak_ref` opt-out) as prior art for one always-weak mechanism instead of a second mixin.
