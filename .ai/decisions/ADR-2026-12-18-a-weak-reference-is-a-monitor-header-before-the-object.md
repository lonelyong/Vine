# ADR-2026-12-18: a weak reference for RefCounted is a monitor header before the object

- Status: accepted (design); implementation not started, tracked by `../backlog/base-core.md` `T1`
- Date: 2026-12-18
- Related: `../design/base-weak-reference.md` §2, §4, §7; `ADR-2026-12-10-liveness-is-a-lease-the-value-states.md`; `src/base/core/sdk/vine/RefCounted.hpp`, `intrusive_ptr.hpp`, `Lease.hpp`

## Background

`RefCounted<Derived>` keeps its strong atomic counter inside the object and deletes the object when it reaches zero; `intrusive_ptr<T>` owns it through ADL. The tree has no way to hold a non-owning reference that can be atomically **upgraded** to an owning one from another thread. `Lease<T>` is not that: it answers liveness at a load through a shared `detail::LeaseCell`, returns a `raw_ptr`, has no strong count and must not keep the target alive, which is why `ADR-2026-12-10` chose it for the residency caches.

The requirement is `std::weak_ptr::lock()` over an intrusive object: a handle that does not keep the object alive, whose `lock()` from any thread returns either an owning `intrusive_ptr<T>` that keeps the object alive or an empty pointer when it is gone. The difficult part is the single race named in the 2008 boost-users thread: the last strong release on one thread and `lock()` on another must have one linearization point. Reading a target pointer and then adding a reference can lose to the object's destruction between the two steps (use-after-free), and clearing a target during the destructor or in a member's destructor invalidates weak handles too late (the strong count's `1 -> 0` transition and the clearing are not one atomic event). A weak handle's lookup also has to stay readable after the payload's destructor has run, so the state that answers `lock()` must live in storage that outlives the payload.

`ADR-2026-12-10` rejected putting a control block on every `RefCounted` type for the four watched residency values, because the types that never need weak references would all pay. That rejection still holds; the capability has to be opt-in.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Add weak support to `RefCounted<Derived>` for every type | one mechanism | pays header bytes and an extra release RMW for all reference-counted types though most never need weak (`G10`, `G14`); contradicts `ADR-2026-12-10` option E |
| B. Separate control block that holds the strong count (`std::shared_ptr` model) | well-known layout | every `intrusive_ptr` copy loads and chases a stored block pointer (extra load, likely a second cache line); a second allocation per object; the strong hot path regresses (`G10`) |
| C. Opt-in `WeakRefCounted<Derived>` (empty base) + `detail::MonitorBlock` co-allocated before the payload + `weak_intrusive_ptr<T>` | strong path stays one in-object RMW at a constant displacement; `sizeof(Derived)` unchanged; one allocation; `lock()` one CAS; counters outlive the payload; only opted-in types pay | header bytes on every opted-in allocation; post-destruction storage retained until the last weak drops; class-scope allocation contract to honour (`C6`) |
| D. Two counters as members of `WeakRefCounted` + split destroy/deallocate | no header displacement | the counters' lifetime ends with `~Derived()` while `lock()` must read them afterwards (undefined behaviour); grows the payload layout; still needs deallocation without `delete`, which the mixin cannot select portably for custom allocation functions |
| E. Extend `Lease<T>` with a `lock()` | reuses the existing cell | `Lease` has no strong count; sharing `RefCounted`'s count would add a second atomic to every strong op, and the residency tables would pay for an upgrade they do not need (`G1`, `G14`) |
| F. Keep the count in the object and protect `lock()` with a mutex, pin count or hazard pointer | no header | `lock()` takes two extra atomics or blocks; a preempted locker can stall the last release (deadlock risk) (`G10`, `G11`) |
| G. Lazy monitor allocation on the first weak handle plus a pointer member in the object | never pays for unused weak | the pointer member is decided by cost and grows every object's layout (`G14`); one allocation and a lazy-init race on the weak path |
| H. Use `std::shared_ptr` / `std::weak_ptr` for these types | standard provides weak | changes the ownership vocabulary for these types, adds a control block to every object, and leaves two ownership models in one module (`G6`) |

Chosen: **C**, with public names `WeakRefCounted<Derived>` and `weak_intrusive_ptr<T>` and the private `detail::MonitorBlock`; the strong-count rule is shared with `RefCounted` through an internal helper so the memory-order logic exists once.

## Decision

- `WeakRefCounted<Derived>` is an opt-in CRTP mixin and an **empty base**: no data member. It provides the host's class-scope `operator new` / `operator delete` (normal, sized, aligned, sized aligned; array forms deleted), the hidden ADL friends `intrusive_ptr_add_ref` / `intrusive_ptr_release`, `weakRef()` and `useCount()`. A type inherits either `RefCounted<Derived>` or `WeakRefCounted<Derived>`, never both.
- `operator new` allocates `header_offset + sizeof(Derived)` in one block, where `header_offset = round_up(sizeof(detail::MonitorBlock), alignof(Derived))`; it placement-constructs `MonitorBlock{strong = 0, weak = 1}` at the start and returns the payload pointer at `base + header_offset`. `operator delete` recovers the base by subtracting `header_offset` and calls the matching global deallocation (the compiler uses it when a constructor throws).
- `detail::MonitorBlock` is two `std::atomic<std::uint32_t>`: `strong` (strong owners) and `weak` (storage keepers; starts at 1 as the allocation's implicit token). `intrusive_ptr_add_ref` is `strong.fetch_add(1, relaxed)`; the last strong release is `strong.fetch_sub(1, acq_rel) == 1`, destroys the payload in place with `static_cast<Derived*>(p)->~Derived()`, then drops the implicit weak token (`weak.fetch_sub(1, acq_rel) == 1` frees the allocation). Weak mint/copy is `weak.fetch_add(1, relaxed)`; weak drop is `weak.fetch_sub(1, acq_rel)` and frees the allocation on old value 1.
- `weak_intrusive_ptr<T>` stores only the payload `T*`; `lock()` loads `strong` relaxed, returns empty on 0, otherwise compare-exchanges `n -> n + 1` with `acquire`/`relaxed` and returns `intrusive_ptr<T>(px_, false)` adopting the increment. A successful CAS is ordered before the `1 -> 0` transition, and 0 is absorbing, so the result is either a valid owning pointer or empty; no lock, no allocation, no callback. `expired()` is a relaxed-load snapshot (`strong == 0`).
- The payload's destructor runs on the thread of the last strong release, before the implicit weak token is dropped; weak handles only delay storage reclamation. The destruction path calls nothing (`ADR-2026-12-10`'s no-callback rule stays).
- `RefCounted<Derived>`, `intrusive_ptr<T>`, `Lease<T>`, the residency tables and the ownership vocabulary are unchanged; the residency caches stay on `Lease`.

## Consequences

- Good: `lock()` is safe against the last release in the same linearization as `shared_ptr` (a successful CAS is ordered before `1 -> 0`; 0 never becomes non-zero); the strong path stays one atomic RMW with no stored pointer; `sizeof(Derived)` and `alignof(Derived)` are unchanged; `lock()` allocates nothing, takes no lock, and costs one relaxed load on a dead object or one CAS on a live one; no callbacks can re-enter code from a destructor; only the types that opt in pay anything, preserving `ADR-2026-12-10`'s rejection of a per-`RefCounted` control block.
- Bad / cost: every opted-in allocation grows by `header_offset` (8 bytes for `alignof <= 8`, rounded up to the payload's alignment); the destruction path adds one `weak` RMW; storage remains allocated until the last weak handle drops (only the payload's bytes, not the resources its destructor released); the mixin imposes the construction contract `C6` (scalar `new` / `make_intrusive` only; no stack, array, placement, `make_shared` or derived `operator new`), and `~Derived` must be accessible from the mixin as it already is for `RefCounted`.
- Trigger to reopen: a consumer needs notification at the instant of death (the no-callback rule rejects it here); a consumer needs weak base/derived conversion (this handle binds `T` to the complete allocated type); or the implementation batch measures that the header layout costs more on a hot path than a separate control block (then re-price option B with numbers). No numbers are measured yet because the design is landed before the implementation (`T1`).

## Evidence

- `src/base/core/sdk/vine/RefCounted.hpp` - in-object `refs_`, relaxed add, `acq_rel` release and `delete` on the last reference: why an in-object count cannot answer `lock()` after destruction.
- `src/base/core/sdk/vine/intrusive_ptr.hpp` - the ADL `intrusive_ptr_add_ref` / `intrusive_ptr_release` contract and the non-adding constructor `intrusive_ptr(T*, false)` adopted by `lock()`.
- `src/base/core/sdk/vine/Lease.hpp` and `ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` - liveness-only design and option E's rejection of a weak handle on every `RefCounted` type.
- boost-users 2008 thread "weak_ptr for intrusive_ptr": Alan M. Carroll's `intrusive_monitor` / `weak_intrusive_ptr` proposal (`https://listarchives.boost.org/boost-users/2008/08/39563.php`), Peter Dimov's race reply (`https://listarchives.boost.org/boost-users/2008/08/39569.php`) and Carroll's follow-up (`https://listarchives.boost.org/boost-users/2008/08/39576.php`).
- `../design/base-weak-reference.md` §2.4 for the linearization proof, §2.9 for the performance budget the implementation batch must measure, and §8 for the acceptance cases (`T1`).

## Correction 2026-12-18 (implementation)

- Implemented in `src/base/core/sdk/vine/WeakReference.hpp`; the ADR's original `strong`/`weak` protocol is unchanged, but the storage fields were widened for the public headers: `detail::MonitorBlock` is `strong`, `weak`, `void* payload`, `std::size_t alignment` (24 bytes on x86-64), and `weak_intrusive_ptr<T>` stores the block pointer (8 bytes) instead of `T*`. `lock()` reads `block->payload` after the successful CAS; `operator delete` and the weak drop free through the stored alignment. This keeps `weak_intrusive_ptr` members and destructors usable where `T` is incomplete (`OutputRegistry`, `PassRegistry`, `DiagnosticsHandle`) and avoids `alignof(T)` in the handle (design D10).
- Migrated `Buffer<T>` (core) and `GeometryDescription`, `ShaderProgramDescription`, `Texture`, `RenderEngine` (graphics) from `RefCounted` + `LeaseCell` to `WeakRefCounted`; removed their `lease_cell_` and `lease()` and replaced the runtime's `Lease` fields with `weak_intrusive_ptr`/`expired()`/`lock()`. `Lease<T>` remains a public liveness-only primitive (`Lease.hpp`, `LeaseTest.cpp`) but `src/` has no `LeaseCell` owner left. `VN_RENDER_BACKEND_ABI_VERSION` moved 29u -> 30u for the layout/surface move.
- Tests: `tests/test_core/WeakReferenceTest.cpp`; `test_core`, `test_graphics` and `test_vk` pass on 2026-12-18.

## Correction 2026-12-18 (unified mixin)

- The opt-in `WeakRefCounted` mixin is merged into `RefCounted`: `RefCounted<Derived>` is the single reference-counted base (empty base + co-allocated `detail::MonitorBlock` header + class-scope `operator new`/`operator delete` + hidden ADL friends + `weakRef()`/`useCount()`), and `WeakReference.hpp` is deleted in favour of `RefCounted.hpp`. Every `RefCounted` type now supports `weak_intrusive_ptr<T>`; the five watched types changed their base name from `WeakRefCounted` to `RefCounted`.
- Reason: `RefCounted` is a self-contained ownership system rather than a `std::shared_ptr` counterpart, and its derived types are non-trivial heap objects, so weak capability belongs on the one mixin (`G1`, `G6`, `G14`); always-weak allocation headers are the industry family Rust `Arc`, `std::make_shared` and C++/WinRT `winrt::implements` follow. The cost is paid by every `RefCounted` allocation: `header_offset` bytes (24 on x86-64 rounded to payload alignment; the 8-byte in-object counter is removed), one extra `weak.fetch_sub(acq_rel)` on the last strong release, and the scalar-new construction contract `C6`.
- A further-derived class must keep the mixin's `Derived` at offset zero and must not raise alignment above `alignof(Derived)` (`C7`, `P7`); a tail pointer / runtime offset is not stored.
- ABI: every graphics type deriving `RefCounted` changed layout and gained `weakRef()`; `VN_RENDER_BACKEND_ABI_VERSION` moved 30u -> 31u (`31 3681e7055def47519b9fc287d62357024ffb72907740595455fe9d7aa529d970`).
- Tests: `tests/test_core/WeakReferenceTest.cpp` covers the unified mixin, including a further-derived class and a secondary base; `test_core`, `test_graphics` and `test_vk` pass on 2026-12-18.
