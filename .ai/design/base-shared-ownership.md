# base/core shared ownership: sptr, wptr and make_shared

> **Status**: implemented (header and tests landed; the legacy `RefCounted` family stays in the tree, frozen and unused by new code)
> **Last verified**: 2026-12-18
> **Scope**: the pointer vocabulary and factory-created control-block shared-ownership system in `base/core`: `raw_ptr<T>`, `sptr<T>`, `wptr<T>`, `make_shared<T>()`, the always-available `weakThis(object)` self-weak function, and coexistence with the existing `RefCounted` / `intrusive_ptr` family. `raw_ptr<T>` shares the public `ptr.hpp` header with `sptr` / `wptr` without changing its non-owning semantics; the design does not change `Lease<T>`, `std::shared_ptr`, or geometry/model value types.
> **Sources**: implemented in `src/base/core/sdk/vine/ptr.hpp` and `tests/test_core/SharedPtrTest.cpp`; the former raw-pointer header is folded into `ptr.hpp`; legacy implementation in `src/base/core/sdk/vine/RefCounted.hpp`, `src/base/core/sdk/vine/intrusive_ptr.hpp`, `src/base/core/sdk/vine/Lease.hpp`; existing design in `.ai/design/base-weak-reference.md`; current self-keep sites in `src/base/windowing/src/Window.cpp`, `src/viz/graphics/src/RenderEngine.cpp`.
> **Backlog**: `../backlog/base-core.md`

## 1. Overview

### 1.1 Problem and Background

The current ownership system couples object identity and reference counting. A type derives `RefCounted<Derived>`, which supplies class-scope `operator new` / `operator delete` (the co-allocated `detail::MonitorBlock`), hidden ADL reference functions, `weakRef()` and `useCount()`. That gave the tree a fast 8-byte `intrusive_ptr` and weak handles reachable from `this`, but it made ownership part of the class contract: an object adopted by `intrusive_ptr` must be scalar-heap allocated through the mixin, `std::make_shared` and placement allocation are forbidden, and a further-derived type must keep the mixin at offset zero with an alignment bound.

Two needs do not fit that model well. Ordinary classes and business objects that happen to be shared should not have to inherit an ownership base or give up ordinary construction and value semantics. Shared handles should be creatable only by a factory or by copying another handle, so a raw `T*`, a stack object or a `std::vector` element cannot accidentally be adopted. At the same time, deleting the existing system in the same change would touch a large public surface and every consumer at once.

This design introduces a second, factory-owned ownership system with the requested public names `sptr<T>`, `wptr<T>` and `make_shared<T>()`. The existing `RefCounted`, `intrusive_ptr`, `weak_intrusive_ptr` and `make_intrusive` implementation stays in the tree unchanged but frozen: new code uses the new system, and migration moves consumers type by type. The two systems do not convert to each other.

### 1.2 Goals

- **One allocation per shared object**: `make_shared<T>` allocates a control block and the `T` payload in one block; there is no second heap allocation, and `sizeof(T)` / `alignof(T)` are unchanged because `T` needs no ownership base or counter member.
- **Factory-only ownership**: `make_shared<T>` is the only operation that creates a control block. `sptr<T>` is obtained from the factory, a copy/move, a compatible converting handle or a cast; `wptr<T>` is obtained from `sptr<T>`, a copy/move, `weakThis` of an exact factory object or a weak `lock()` result. No arbitrary raw pointer, `new T` or stack object can enter either handle.
- **Exact destruction without a base requirement**: the control block carries type-erased operations bound to the type passed to `make_shared`, so a `sptr<Base>` converted from a derived handle still destroys the complete `T` with the correct destructor.
- **Ordinary values stay ordinary**: a class managed by `sptr` need not derive anything, override class allocation functions or hide its destructor. A stack, member or vector `T` is a legal plain object, but it cannot be passed where a `sptr<T>` is required.
- **Thread-safe strong and weak counts**: copying and dropping strong handles, copying and dropping weak handles, `lock()`, and the last release/destroy sequence are race-safe with no lock and no allocation on `lock()`.
- **No callback on death**: the strong `1 -> 0` transition destroys the payload and the weak `1 -> 0` transition frees the allocation; no observer list, lock or allocation runs on that path.
- **Always-on self-weak**: every object created by `make_shared<T>` can turn `this` into a weak/owner guard through `weakThis(object)`, with no opt-in base, no per-object weak-self member and no extra object bytes; `RenderEngine` and `Window` use it for their keep-alive guards.
- **Safe coexistence**: legacy code keeps compiling and its tests keep passing while new code uses the new header; adding the new header is additive until migration changes public signatures.

### 1.3 Non-goals

- No deletion, rename or refactor of `RefCounted`, `intrusive_ptr`, `weak_intrusive_ptr`, `make_intrusive` or `Lease` in this design batch.
- No conversion or interoperability between `sptr` / `wptr` and `intrusive_ptr` / `weak_intrusive_ptr` / `std::shared_ptr` / `std::weak_ptr`.
- No adoption of a stack, member, container, placement-new or plain-`new` object by `sptr` or `wptr`; `sptr` is not a wrapper that remembers an external lifetime.
- No array support (`make_shared<T[]>`), no aliasing constructor, no custom allocator parameter, no death callback and no observer list in the first round.
- No `enable_shared_from_this`-style base or per-object weak-self member; self-weak is derived from the co-allocated block and requires the exact factory-created pointer.
- No change to `raw_ptr<T>`, `Lease<T>`, `std::span`, or the existing `std::shared_ptr<const T>` immutable-value convention.
- No change to legacy `RefCounted` ABI or to its design page; migration and deletion are separate later work.

### 1.4 One-paragraph Conclusion

`make_shared<T>` creates one allocation holding a `detail::ControlBlock` at its base and an aligned `T` after it. The block stores a pointer to a static per-`T` `ControlOps` table, the exact payload address, an atomic strong count started at 1 (owned by the returned handle) and an atomic weak count started at 1 (the allocation's implicit token). `sptr<T>` stores `{block, T*}` (16 bytes on x86-64), `wptr<T>` stores the same pair without keeping the payload alive; no raw-pointer constructor exists. The last strong release destroys the exact `T` through `block->ops->destroy`, then drops the implicit weak token; the last weak drop frees the allocation through `block->ops->deallocate`. `T` inherits nothing, `sizeof(T)` does not change, `lock()` is one CAS, and `weakThis(this)` recovers the block from the exact factory-created object for `this`-based keep-alive guards, with no opt-in base and no extra object bytes. Legacy `RefCounted` remains compiled and frozen, unused by new code.

## 2. Design Points

### 2.1 A factory-owned control block, not an object base (G1, G5, G12)

- **What it is**: ownership lives in `detail::ControlBlock` created by `make_shared<T>`, not in a `RefCounted<Derived>` base or a counter member of `T`. A managed class can be an ordinary polymorphic or non-polymorphic class with its own bases and constructors.
- **Why**: the object's type states its domain role, not its ownership mechanism; removing the base lets ordinary business types and multiple-inheritance types share ownership through the same mechanism. The factory is the one creation point, so no per-class `operator new` or friend macro is needed to enforce it.
- **Boundary**: only `make_shared<T>` creates a `ControlBlock`; `sptr` and `wptr` only observe or acquire existing blocks. Legacy `RefCounted` stays a separate system and never backs `sptr`.

### 2.2 Handles are `{ControlBlock*, T*}` and the block carries typed ops (G4, G10, G14)

- **What it is**: `sptr<T>` and `wptr<T>` each store two pointers: a `detail::ControlBlock*` and the `T*` this handle names. The block is 24 bytes on x86-64: `const ControlOps* ops` (8), `void* object` (8), `std::atomic<std::uint32_t> strong{1}` (4), `std::atomic<std::uint32_t> weak{1}` (4). `ControlOps` is a static table per `T` holding `destroy(void*) noexcept` and `deallocate(ControlBlock*) noexcept`.
- **Why**: storing the `T*` beside the block supports arbitrary base subobjects and multiple inheritance, const conversion, `dynamic_pointer_cast` and weak `lock()` reconstruction without requiring `T` at offset zero. `block->object` keeps the exact payload address passed to `make_shared`, so destroy always runs the most-derived `T` destructor even when the handle names a base. The per-`T` ops table adds one pointer to the block and no per-object vtable or stored size/alignment.
- **Boundary**: the block layout is internal; public handles only promise two pointers' worth of state and the documented conversion semantics. A block-only 8-byte handle was rejected because it cannot represent an adjusted base pointer (`D2`).

### 2.3 Counts, destruction and reclamation (G1, G10, G11)

- **What it is**: initial `strong = 1`, `weak = 1`. Strong copy adds one relaxed RMW; the last strong release (`fetch_sub(1, acq_rel)` observing 1) calls `ops->destroy(block->object)` once, then drops the implicit weak token; the last weak release (`fetch_sub(1, acq_rel)` observing 1) calls `ops->deallocate(block)`. Weak mint/copy adds one relaxed RMW. `lock()` uses a relaxed initial load and a CAS loop that increments only from a nonzero count, with acquire on success and relaxed on failure; `expired()` is one relaxed load. Zero is absorbing.
- **Why**: the block, not the payload, owns the counters, so weak handles can safely observe the object after its destructor has run. The implicit weak token keeps the block and payload bytes alive while `ops->destroy` executes, including when the destructor releases weak handles or mints a weak handle. The destroy path runs no observer, lock or allocation.
- **Boundary**: the payload's lifetime ends at strong zero; its bytes remain allocated until weak zero. `block->ops` and `block->object` are immutable after factory publication. Error handling is unchanged in shape from `std::shared_ptr`: an object destructor is expected not to throw.

### 2.4 Factory-only construction and ordinary values (G4, G11, G12)

- **What it is**: `make_shared<T>(args...)` is the only operation that creates a shared object. `sptr<T>` has no constructor from `T*`, and no `new` path; `wptr<T>` has no constructor from `T*` and only reports emptiness or `lock()`s to a strong handle. A stack, member, vector or ordinary-heap `T` exists as an ordinary value and has no block; `sptr<T>(raw)` does not compile, and `std::shared_ptr` does not convert.
- **Why**: the type itself stays unrestricted (it may be stack-allocated, copied or used by value), while shared ownership has one explicit creation route. This removes the legacy C6 rule from the type and moves the restriction to the public handle API, where it is checked at compile time without deleted constructors, hidden destructors or class-scope allocation functions.
- **Boundary**: a `sptr`-managed object is created only through its factory; a plain object can never be promoted to shared ownership. `make_shared<T>` still requires `T` to be complete and its constructor/destructor accessible from the factory, and it does not provide a conversion from `std::shared_ptr`.

### 2.5 Always-on self-weak through `weakThis(object)` (G1, G8, G10, G11)

- **What it is**: every `make_shared<T>` payload sits at `detail::blockPayloadOffset<T>()` after its control block, so the block address is recoverable from a pointer to the exact factory-created object. The free function `weakThis(T* object)` checks that the block is published (`block->object == object`) and returns a `wptr<T>` (or `wptr<const T>` for a const pointer) over that block; null and construction-time calls return empty because the factory publishes `block->object` only after `T` construction returns.
- **Why**: `RenderEngine::self()` and `Window::processEvents()` need a `this`-based keep-alive guard. An opt-in base adds a public type and a per-type declaration; a mandatory base or member adds bytes to every object (`D8`); taking an owner handle in each method churns host APIs (`D11`). Recovering the block from the co-allocated header gives every factory object the guard with zero object bytes and no opt-in.
- **Boundary**: the pointer must name the exact object created by `make_shared<T>` for the unqualified pointer type; an inherited method invoked through a non-zero-offset base subobject, a stack/member/vector object or any other non-factory pointer has no valid block and is outside the contract (`P4`, `P15`). The factory publishes the payload address after construction, so a constructor-time call returns empty and a throwing constructor cannot leak a weak handle. `weakThis` never creates a block and never adopts a raw pointer into a strong handle; `lock()` remains the only weak-to-strong operation.

### 2.6 Coexistence with the legacy `RefCounted` family (G1, G6, G14)

- **What it is**: `RefCounted.hpp`, `intrusive_ptr.hpp`, `weak_intrusive_ptr`, `make_intrusive` and `Lease` remain in the tree and their tests continue unchanged. They are frozen: no new derived types and no new uses in new code. The new system is independent and has no conversion operators to or from legacy handles.
- **Why**: a whole-tree public API and ABI change at once would mix the new semantics with the migration review; keeping the legacy system compiled preserves existing binaries and tests while new code adopts the new names. The two systems have different handle sizes, construction rules and lifetime protocols, so a hidden conversion would violate `G1` and create ambiguous ownership.
- **Boundary**: migration moves a type wholly from one system to the other; no object is managed by both. `Lease<T>` remains a separate liveness-only primitive for values with no strong shared owner. Removing the legacy headers is a later, separately triggered change when no consumer remains.

### 2.7 Names, namespace and the `std::make_shared` collision rule (G4, G6, G12)

- **What it is**: the public names are `vn::raw_ptr<T>`, `vn::sptr<T>`, `vn::wptr<T>`, `vn::make_shared<T>()` and `vn::weakThis(T*)` in `src/base/core/sdk/vine/ptr.hpp`. There is no global alias and no separate `make_intrusive`-style entry for this system. `sptr` / `wptr` are intentionally short handles; the header and documentation carry their exact contract.
- **Why**: the owner chose these names for concise call sites and parity with familiar shared-pointer vocabulary. The names are shorter than the descriptive alternatives (`D9`), and `vn::make_shared` shares a name with `std::make_shared`; that is a documented trade-off, not an accidental alias.
- **Boundary**: every call site must qualify `vn::make_shared` or use a narrow `using vn::make_shared;` inside one `.cpp`; public headers must not combine `using namespace vn` and `using namespace std`, where unqualified `make_shared<T>` would be ambiguous. Existing `make_intrusive` names are not renamed in this design because the legacy system stays intact (`P1`).

### 2.8 Cost budget and comparison with the legacy intrusive handle (G10)

- **What it is**: both systems use one allocation and a 24-byte header for a typical 8-aligned `T` (`MonitorBlock` vs `ControlBlock`), and both keep the object layout unchanged. The new handle is 16 bytes (`block`, `T*`) against the legacy 8-byte `intrusive_ptr` (`T*` only); every strong operation loads the block pointer already held in the handle, and the last strong release adds one indirect call through `ops->destroy` and the last weak release one through `ops->deallocate`.
- **Why**: the extra handle word pays for arbitrary base-pointer conversion, a stored payload address for correct most-derived destruction and weak `lock()` without compile-time offset assumptions. The design accepts this cost in exchange for removing the base, class-scope allocation and offset-zero constraints; a block-only layout (`D2`) would recover 8 bytes by giving those properties up.
- **Boundary**: the implementation must measure the final handle size, allocation overhead and strong/weak operations before migration; if a measured hot path misses its budget, the decision is revisited with numbers, not by silently mixing legacy and new handles in one type (`P9`).

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | `make_shared<T>` factory and allocation | Creates one allocation containing the control block and aligned `T`, initializes counts and ops, publishes the payload, returns the first owning handle | implemented |
| F2 | `sptr<T>` strong handle | `{block,T*}` owning handle with copy/move, converting and cast operations, no raw-pointer constructor | implemented |
| F3 | `wptr<T>` weak handle | `{block,T*}` non-owning handle with `lock()`, `expired()` and no dereference or raw escape | implemented |
| F4 | Control block destruction and reclamation | Type-erased exact-`T` destroy at strong zero; aligned deallocation at weak zero | implemented |
| F5 | Factory-only construction contract | Plain stack/heap/vector objects remain ordinary values and cannot enter a handle | implemented |
| F6 | `weakThis(object)` self-weak access | Always-on block lookup for `this`-based keep-alive guards, with no opt-in base or per-object bytes | implemented |
| F7 | Legacy coexistence | Existing `RefCounted` / `intrusive_ptr` family stays frozen and non-interoperable | implemented |

### 3.2 F1 `make_shared<T>` factory and allocation

- **Behaviour**: `make_shared<T>(args...)` allocates `offset + sizeof(T)` bytes through the matching global allocation function, with the maximum alignment of the block and `T`; constructs `ControlBlock` at the base with `ops` for `T`, `strong = 1` and `weak = 1`; constructs `T` in place at the aligned payload address; publishes `block->object` after construction; and returns `sptr<T>` adopting the initial strong count without an extra atomic increment. If `T` construction throws, the allocation is freed without invoking `T`'s destructor and `block->object` never becomes published.
- **Constraints**: `C1`, `C5`, `C9`.
- **Requirements**: `R1`, `R2`, `R5`.
- **Acceptance**: `T1`, `T7`.
- **Caveats**: `P11`, `P13`.

### 3.3 F2 `sptr<T>` strong handle

- **Behaviour**: `sptr<T>` is default/null-constructible, copyable and movable, and converts from `sptr<U>` when `U*` is convertible to `T*` (including base and const conversion); `static_pointer_cast`, `dynamic_pointer_cast` and `const_pointer_cast` preserve the block and adjust the stored pointer; `dynamic_pointer_cast` yields an empty handle on failure. It exposes `get()`, `operator->`, `operator*`, `operator bool`, `hasValue()`, `useCount()` (a snapshot query), `reset()` and `swap()`. Copy adds one strong reference; destruction releases one; the last release runs the F4 path. It has no constructor from `T*`, no `release()` and no conversion to `intrusive_ptr` or `std::shared_ptr`.
- **Constraints**: `C2`, `C3`, `C4`, `C8`.
- **Requirements**: `R3`, `R4`, `R6`.
- **Acceptance**: `T2`, `T5`, `T6`.
- **Caveats**: `P2`, `P5`, `P12`, `P14`.

### 3.4 F3 `wptr<T>` weak handle

- **Behaviour**: `wptr<T>` is default/null-constructible, copyable and movable, and constructs from `sptr<U>` or another `wptr<U>` with compatible pointer conversion. It exposes `lock()`, `expired()`, `reset()` and `swap()`, and has no `get()`, dereference or release. `lock()` returns an owning `sptr<T>` using the stored `T*` and the block's incremented strong count, or an empty `sptr<T>` when the strong count is zero. `expired()` returns a snapshot of `strong == 0`.
- **Constraints**: `C2`, `C3`, `C4`, `C8`, `C9`.
- **Requirements**: `R3`, `R4`.
- **Acceptance**: `T3`, `T4`, `T8`.
- **Caveats**: `P3`, `P4`, `P6`, `P8`.

### 3.5 F4 Control block destruction and reclamation

- **Behaviour**: `detail::ControlBlock` holds an immutable `ops` pointer, an immutable `object` pointer, atomic `strong` and `weak` counts. The strong `1 -> 0` transition calls `ops->destroy(block->object)` exactly once, then decrements the implicit weak token; the weak `1 -> 0` transition calls `ops->deallocate(block)` exactly once. `ops->destroy` invokes `std::destroy_at` on the exact `T` created by the factory; `ops->deallocate` frees the whole block using the allocation's alignment. Neither path locks, allocates or invokes a callback other than the object's own destructor.
- **Constraints**: `C1`, `C2`, `C7`, `C10`.
- **Requirements**: `R1`, `R4`, `R5`, `R8`.
- **Acceptance**: `T1`, `T4`, `T5`, `T10`.
- **Caveats**: `P6`, `P7`, `P8`, `P11`.

### 3.6 F5 Factory-only construction contract

- **Behaviour**: the only way to create a shared object is `make_shared<T>`; the only way to obtain `sptr<T>` is the factory, copy/move, a compatible conversion or `lock()`; the only way to obtain `wptr<T>` is a strong handle, a compatible weak copy/conversion, `weakThis` of the exact factory object or `wptr` copy/move. There is no public constructor accepting `T*`, `std::shared_ptr<T>` or a null-with-block state. A plain `T` on the stack, as a member, in a `std::vector`, or from plain `new` remains an ordinary value; no API converts it to `sptr<T>`.
- **Constraints**: `C4`, `C5`, `C6`.
- **Requirements**: `R6`, `R9`.
- **Acceptance**: `T6`, `T9`.
- **Caveats**: `P2`, `P9`, `P15`.
- **Status note**: the type itself is not restricted; only the existence of a handle is restricted to the factory and copies.

### 3.7 F6 `weakThis(object)` self-weak access

- **Behaviour**: `weakThis(T* object)` recovers the control block from the exact factory-created object pointer and returns a `wptr<T>` (or `wptr<const T>` for a const pointer), adding one weak reference. It returns empty for null and while the object is still in its constructor (the factory publishes `block->object` after construction). `RenderEngine::self()` can become `weakThis(this).lock()`; `Window::processEvents()` can use the same guard; no base class, no per-type opt-in and no per-object storage are required.
- **Constraints**: `C6`.
- **Requirements**: `R7`.
- **Acceptance**: `T8`.
- **Caveats**: `P4`, `P10`, `P15`.

### 3.8 F7 Legacy coexistence

- **Behaviour**: `RefCounted<T>`, `intrusive_ptr<T>`, `weak_intrusive_ptr<T>`, `make_intrusive<T>` and `Lease<T>` stay in their current headers with their current contracts and tests. New public types live in `src/base/core/sdk/vine/ptr.hpp` together with the existing `raw_ptr<T>` alias. No implicit or explicit conversion exists between the two ownership systems. Existing consumers migrate separately; until then both systems are identifiable by their headers and spelling.
- **Constraints**: `C11`.
- **Requirements**: `R9`.
- **Acceptance**: `T9`, `T11`.
- **Caveats**: `P9`.

## 4. Public Interface

### 4.1 New public types and operations

| Interface | Contract | Notes |
|---|---|---|
| `sptr<T>` | Owning handle `{block, T*}`; copy/move, compatible conversions and casts; `get`, `operator->`, `operator*`, `operator bool`, `hasValue`, `useCount`, `reset`, `swap`; no raw constructor | Implemented in `src/base/core/sdk/vine/ptr.hpp`; 16 bytes on x86-64 |
| `wptr<T>` | Weak handle `{block, T*}`; from `sptr<T>` / compatible weak / `weakThis`; `lock()`, `expired()`, `reset()`, `swap()`; no raw access | Implemented in `ptr.hpp`; 16 bytes on x86-64 |
| `make_shared<T>` | Factory template `make_shared<T>(Args&&...)` returning `sptr<T>` from one allocation | Sole owning creation entry; no array/custom allocator overload |
| `weakThis` | Free function `weakThis(T* object)` returning `wptr<T>` / `wptr<const T>`; empty for null or while construction has not published the payload; requires the exact factory-created pointer | No opt-in base or per-object bytes |
| `static_pointer_cast` | Returns a new `sptr<T>` sharing the block with `static_cast<T*>(p)` | Same family of free functions as legacy pointer casts |
| `dynamic_pointer_cast` | Returns a new `sptr<T>` sharing the block, or empty when the dynamic cast fails | Does not destroy or alter the source handle |
| `const_pointer_cast` | Returns a new `sptr<T>` sharing the block with a const-adjusted pointer | Preserves the control block |

### 4.2 Adjacent existing ownership interfaces (unchanged)

| Interface | Contract | Notes |
|---|---|---|
| `raw_ptr<T>` | Non-owning borrow (`T*`); no lifetime extension | Declared in `ptr.hpp`; unchanged semantics and borrow spelling |
| `intrusive_ptr<T>` | Legacy strongly owning pointer for `RefCounted<T>` types through ADL hooks | Frozen; no conversion to `sptr` |
| `weak_intrusive_ptr<T>` | Legacy weak handle over `RefCounted<T>` with `lock()`/`expired()` | Frozen; no conversion to `wptr` |
| `Lease<T>` | Liveness-only borrowed handle over a cell; no upgrade | Unchanged; separate primitive |
| `std::shared_ptr<const T>` | Immutable shared value convention where an immutable shared value is the boundary type | Not interchanged with `sptr`; no public mutable `std::shared_ptr` is added |

### 4.3 Intended declaration shape

The header declares the names and ownership relationships below; the full contracts and Doxygen blocks live in `src/base/core/sdk/vine/ptr.hpp`:

```cpp
namespace vn {

template <class T> using raw_ptr = T*;

template <class T> class sptr;
template <class T> class wptr;

template <class T, class... Args>
sptr<T> make_shared(Args&&... args);

template <class T>
wptr<T> weakThis(T* object) noexcept;

template <class T, class U>
sptr<T> static_pointer_cast(const sptr<U>& source) noexcept;
template <class T, class U>
sptr<T> dynamic_pointer_cast(const sptr<U>& source);
template <class T, class U>
sptr<T> const_pointer_cast(const sptr<U>& source) noexcept;

} // namespace vn
```

`make_shared` is the only declaration that allocates a block; `weakThis` and the casts only observe an existing block, and `lock()` is the only weak-to-strong operation. The API avoids mechanical `[[nodiscard]]`: the header states in prose when a returned handle must be kept (`P3`), rather than warning on every query.

### 4.4 Ownership vocabulary after migration

| Spelling | Meaning | Status in this design |
|---|---|---|
| `sptr<T>` | Shared, owning, factory-created handle; keeps the object alive | New primary shared-ownership vocabulary |
| `wptr<T>` | Weak observer of an `sptr`-managed object; upgrade only through `lock()` | New weak vocabulary |
| `raw_ptr<T>` | Borrowed non-owning pointer, valid for the call or documented scope | Existing, unchanged |
| `intrusive_ptr<T>` | Legacy intrusive owner requiring `RefCounted<T>` | Frozen legacy; migration removes uses, not the header yet |
| `std::shared_ptr<const T>` | Immutable shared value in a boundary that already uses it | Existing; not a synonym for `sptr` |
| `Lease<T>` | Liveness-only probe with no strong count | Existing; unchanged |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

| # | Constraint |
|---|---|
| C1 | The `ControlBlock` is at the start of the same allocation as the payload, with the payload aligned after it; `ops` and `object` are immutable after factory publication; the block's lifetime strictly contains the payload's lifetime. |
| C2 | Initial counts are `strong = 1` and `weak = 1` (the returned handle owns the strong count and the allocation owns the implicit weak token). Only a strong `1 -> 0` transition destroys the payload, exactly once on the releasing thread; only a weak `1 -> 0` transition deallocates, exactly once; zero is absorbing for `lock()`. |
| C3 | Both handles store a `ControlBlock*` and a `T*`; a null handle has both null. `T*` may name an adjusted base subobject; `block->object` always names the exact object passed to `make_shared<T>`; conversions adjust only `T*` and never change the block. |
| C4 | There is no public raw-pointer constructor or adoption path. `sptr` comes only from `make_shared`, copy/move, a compatible `sptr` conversion or a pointer cast; `wptr` comes only from `sptr`/`wptr` copy or conversion or `weakThis`; `lock()` is the only weak-to-strong acquisition. |
| C5 | `make_shared<T>` accepts one non-array complete object type with constructor/destructor accessible to the factory; it allocates one block through the matching global allocation function (including alignment forms), does not require any base or class-scope allocation function, publishes `block->object` after construction and before returning the handle, and frees the block without calling `~T` if construction throws. No custom allocator parameter or hook exists in this round. |
| C6 | `weakThis(T* object)` returns empty for null and while `block->object` is not yet published (during `T` construction); after publication it derives the block from the exact factory-created pointer and returns a weak handle over it. It never creates a block and requires the pointer to name the exact object created by `make_shared<T>` for its unqualified type; a non-factory pointer or a non-zero-offset base subobject is outside the contract. |
| C7 | Strong/weak counts are 32-bit atomics; overflow is outside the contract. Separate handle objects are thread-safe; concurrent access to one handle object needs external synchronization. Atomically, strong copy is relaxed add, strong release is `acq_rel`, weak copy is relaxed add, weak release is `acq_rel`, `lock()` success is acquire and failure is relaxed, and `expired()` is relaxed. |
| C8 | `useCount()` and `expired()` are snapshots, not reservations; only `lock()` returns a handle that keeps an object alive, and the caller must keep that handle while using the object. |
| C9 | A handle declaration, copy, move, assignment, destruction, `reset`, `swap`, `expired` and `lock` work with an incomplete `T`; `make_shared<T>`, dereference and pointer conversions that need the compared types require complete types. |
| C10 | The destruction path invokes no callback, takes no lock and performs no allocation beyond the object's own destructor semantics; weak handles may outlive the payload and keep only its allocation bytes, not its lifetime. |
| C11 | Legacy `RefCounted` / `intrusive_ptr` / `weak_intrusive_ptr` / `make_intrusive` / `Lease` are unchanged in this design: no deletion, rename, alias, conversion or header dependency from the new system to them. |

### 5.2 Requirements

| # | Requirement |
|---|---|
| R1 | A shared object's block and payload occupy exactly one allocation; construction performs no second allocation and no strong-count atomic RMW for the initial returned handle. |
| R2 | `sizeof(T)` and `alignof(T)` equal the values without any ownership base; the control block adds only allocation-header bytes before the aligned payload. |
| R3 | `lock()` racing the last strong release returns either empty or an owning handle whose object remains alive; no dangling pointer, no resurrection once zero is observed. |
| R4 | Destroying through a base-typed handle destroys the exact `T` created by the factory, including multiple-inheritance/non-zero-offset objects and types without a virtual destructor; deallocation uses matching alignment. |
| R5 | Over-aligned types and a throwing `T` constructor allocate/free through matching forms; a throwing constructor leaks no block and never invokes `~T`. |
| R6 | Raw pointers, plain-`new` objects, stack objects, vector elements and `std::shared_ptr` values cannot be passed where `sptr<T>`/`wptr<T>` is expected; the refusal is a compile error, not a runtime convention. |
| R7 | Every factory-created object can obtain a weak self handle through `weakThis(this)` (and an owner guard through its `lock()`); the call returns empty while construction has not published the payload and for null; no base, per-type opt-in or per-object weak-self storage is required. |
| R8 | The last strong release runs the payload destructor exactly once even while weak handles exist; the last weak release frees once; ASan/LSan find no leak and no use-after-free. |
| R9 | Legacy types and tests compile unchanged alongside the new header; new code has no implicit or explicit conversion between the ownership systems. |

### 5.3 Invariants

| # | Invariant |
|---|---|
| N1 | The control block is alive from before `T` is constructed until after the last weak handle drops; `T`'s lifetime is a strict interval inside the block's lifetime. |
| N2 | While `T` is alive `strong > 0`; after the strong `1 -> 0` transition, `strong` is 0 forever (absorbing), `weak` still includes the allocation's implicit token until `ops->destroy` returns, and then equals the number of live weak handles. |
| N3 | A successful `lock()` means the object was alive at the CAS and remains alive while the returned `sptr<T>` exists. |
| N4 | At most one thread observes a strong `1 -> 0` transition and only that thread invokes `ops->destroy`; at most one thread observes a weak `1 -> 0` transition and only that thread invokes `ops->deallocate`. |
| N5 | `block->ops` never changes after the block is constructed and `block->object` is written once before the factory publishes the first handle; a handle's `block_` is null exactly when its `T*` is null (null state) and otherwise names a live block. |
| N6 | `block->object` is the exact `T*` returned by the factory's construction, and `ops` is for that same `T`; any base subobject pointer lives only in a handle's `T*`. |
| N7 | No strong handle exists for a payload once its strong count reaches zero; weak handles never dereference or convert to raw pointers. |
| N8 | `weakThis` never creates a block; it returns empty before `block->object` is published and otherwise returns a weak handle over the same block. It adds no object bytes and no per-type state. |

## 6. Caveats and Traps

### 6.1 Failure modes and their preventions

| # | Trap | How it fails | How to detect | How to prevent |
|---|---|---|---|---|
| P1 | Unqualified `make_shared<T>` with both `vn` and `std` namespaces imported | The call is ambiguous or resolves to `std::make_shared`, returning a different type; headers that use both namespaces fail at parse or type-check time | Compile error naming `make_shared`, or a static_assert that the result is `sptr<T>` | Qualify `vn::make_shared<T>` at every call site; use a narrow `using vn::make_shared;` only in a `.cpp`; never combine `using namespace vn` and `using namespace std` in a public header |
| P2 | Trying to adopt a stack, member, vector or plain-`new` object | No `sptr<T>(T*)` overload exists; the program fails to compile; trying to cast around it must not be offered | Compile-time negative tests; code review of construction sites | Use `make_shared<T>` for shared objects; keep plain objects as values and pass them by reference/`raw_ptr` where borrowing is enough |
| P3 | Treating `expired() == false` as a reservation | The last strong handle can drop immediately after the check; a raw pointer kept beside it dangles | ASan/TSan stress failures; review of check-then-use call sites | Always call `lock()` at the decision point; keep the returned `sptr` while using the object |
| P4 | Calling `weakThis(this)` on a plain object, a non-zero-offset base subobject or an object created by something other than `make_shared<T>` | There is no block at the computed displacement, so the read is outside the contract and can fault or corrupt memory; construction-time calls return empty because `block->object` is not published yet | ASan/TSan failure or empty/incorrect guard at a non-factory call site; test construction-time empty result and factory behavior | Call `weakThis(this)` only from the exact factory-created type (pass the owner handle where an object is not factory-created); keep it out of constructors unless the empty result is wanted; test factory construction, null and constructor-time behavior |
| P5 | Converting a handle to a base pointer and passing it where exact-`T` destroy is expected | The handle's `T*` is base-adjusted, so destroying through it would be wrong if used as the destroy address | ASan/UBSan detections in multiple-inheritance tests; incorrect destructor order | `ops->destroy` always receives `block->object`, never the handle's `T*`; preserve the block in every cast; add a multiple-inheritance destructor-order test |
| P6 | Dropping the implicit weak token too early or destroying twice | The last weak handle can free the block while `~T` is still running, or two threads can call destroy | ASan use-after-free in the destructor; double-destroy counter in tests | Perform strong `1 -> 0` destroy before the implicit weak decrement; use `fetch_sub(acq_rel)` and act only on the returned old value 1; stress the strong/weak race |
| P7 | A `T` destructor that drops or mints weak handles | If the implicit token were already gone, dropping the last weak handle would free the block inside `~T`; if weak self is dropped, the block must stay alive | ASan/UBSan failure when a member `wptr` is destroyed during `~T` | Keep the implicit weak token until `ops->destroy` returns; document that `lock()` during destruction returns empty; test a member weak handle and a weak minted in the destructor |
| P8 | Retaining a weak handle to a type with large inline data | `~T` has run, but the allocation bytes stay until the last weak handle drops; memory profile can look like a leak | Allocation counter or heap profile showing payload bytes alive after destroy | Keep large buffers out of line as in `Buffer` / `Image`, or release weak handles promptly; use `Lease` when only liveness is needed |
| P9 | Mixing new and legacy handles or assuming 8-byte handle size must hold everywhere | Code cannot convert the two systems; a hot path using 16-byte handles and block-pointer indirection can exceed the legacy cost | Compile errors on cross-system calls; benchmark/profile numbers against the cost table in 2.8 | Keep one ownership system per type; measure before migrating a hot type; revisit the cost with measurements rather than adding hidden conversions or keeping both systems in one type |
| P10 | Treating `weakThis(this)` as a handle to a copied/moved object or to a base subobject | A copied plain object has no block; a base subobject at a non-zero offset points somewhere before the payload and is outside the contract | Empty/wrong guard or ASan fault; test that factory objects publish the exact pointer | Keep identity-bearing shared objects constructed by `make_shared`; call `weakThis` only with the exact factory pointer, not with a copied object or adjusted base |
| P11 | 32-bit count overflow | Counters wrap, causing premature destroy or free | Impractical to hit; a debug assertion can check the old value before increment | Keep 32-bit counts out of contract; do not add a branch to the strong copy path |
| P12 | Using `dynamic_pointer_cast` failure as a destroy/ownership transfer | A failed cast returns an empty handle while the source still owns the object; treating the empty result as a move loses the source | Test observes source still alive after failed cast and object destroyed only when source drops | Cast is a query returning a new handle; keep the source handle; only `reset()`/drop releases ownership |
| P13 | `make_shared<T>` with an incomplete type, private constructor/destructor or throwing destructor | Incomplete type fails at `sizeof(T)`/ops instantiation; inaccessible ctor/dtor fails at factory instantiation; a throwing destructor in the destroy path cannot be recovered | Compile errors at the factory; ASan/terminate on throwing destructor | Keep handle declarations incomplete-friendly; make `make_shared` a friend only where a type needs private construction; keep destructors non-throwing |
| P14 | Concurrent mutation of one handle object | Copy assignment on the same `sptr`/`wptr` object from two threads is a data race even though counts are atomic | TSan reports on the handle object, not the counter | Treat each handle as a non-atomic value; give each thread its own copy or external synchronization |
| P15 | Calling an object method that assumes a self handle on an object not created by the factory | A plain object has no block, so `weakThis(this)` is outside the contract; only factory-created objects have a valid published block | Empty guard in a constructor or a non-factory code path; test factory and constructor-time cases | Use `make_shared` for shared owners and call `weakThis(this)` only from the exact factory-created type; otherwise pass the owner handle explicitly |

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Keep `RefCounted<Derived>` as the base behind the new pointer or alias `sptr` to legacy `intrusive_ptr` | Keeps the inheritance/class-scope-allocation/offset-zero restrictions and cannot share ordinary types (`G1`, `G5`, `G12`) | - |
| D2 | Store only `ControlBlock*` in an 8-byte handle | Loses the adjusted `T*` for base subobjects and weak `lock()`; forces offset-zero or restricted conversions (`G4`, `G10`) | - |
| D3 | Allocate a separate control block or wrap `std::shared_ptr` as the public type | A separate block adds a second allocation; a `std::shared_ptr` wrapper brings a foreign vocabulary and raw/shared interop the factory-only rule rejects (`G1`, `G6`, `G10`) | - |
| D4 | Keep a public `T*` constructor, adopt-this, or the legacy `RefCounted::weakRef()` base lookup | Reintroduces accidental adoption into a strong handle; factory-only handles plus `weakThis(object)` (which creates only a weak handle and requires the exact factory object) keep creation closed (`G4`, `G11`) | - |
| D5 | Allow stack/member/vector objects as shared owners through a no-op deleter or hidden header lookup | Cannot guarantee lifetime; a non-factory object has no block; keep plain values and shared objects disjoint (`G4`, `G11`) | - |
| D6 | Put a virtual destructor/deallocate vtable on every control block | Per-object vtable cost and RTTI coupling; a static per-`T` `ControlOps` table plus immutable `object` gives the same exact destruction without a per-object vptr (`G10`) | - |
| D7 | Add a custom allocator parameter or hook now | No consumer today; `make_shared` can be extended without changing handles if a real allocator consumer appears (`G8`) | - |
| D8 | Make every `sptr` type carry a weak-self base or member | Adds a base and 16 bytes to every object; `weakThis(object)` recovers the co-allocated block with no object bytes and no opt-in (`G8`, `G10`, `G14`) | - |
| D9 | Use the longer names `shared_ref` / `weak_ref` / `make_shared_ref` | More descriptive, but the owner chose `sptr` / `wptr` / `make_shared` for concise call sites; the collision and naming debt are documented and tested (`G4`, `G12`) | - |
| D10 | Delete the legacy `RefCounted` family now or silently convert `intrusive_ptr` handles | Breaks a large existing tree and public ABI at once; the frozen coexistence plus staged migration is chosen (`G1`, `G6`, `G14`) | - |
| D11 | Require every self-keep method (`RenderEngine::self()` / `Window::processEvents()`) to take an owner `sptr` parameter | Churns host/public APIs and every caller for a guard the object can obtain from `weakThis(this)` without changing signatures (`G8`, `G11`) | - |
| D12 | Support arrays, aliasing constructors or a `std::weak_ptr` conversion in the first round | No consumer today; array and aliasing semantics complicate the factory-only contract and would be designed when a consumer exists (`G8`) | - |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | One block-plus-payload allocation layout, aligned payload, handle is 16 bytes and `T` layout is unchanged; allocation/free use matching aligned forms | `SharedPtrTest.SingleAllocationAndLayout` |
| T2 | `sptr` copy/move/null/reset/swap/useCount and last-strong destruction behave correctly | `SharedPtrTest.StrongHandleLifecycle` |
| T3 | `wptr::lock()` succeeds while alive and returns empty after the last strong release; `expired()` is a snapshot; dead state is absorbing | `SharedPtrTest.WeakLockAndExpiry` |
| T4 | A concurrent last strong release and `lock()` never yields a dangling or resurrected object; stress under TSan/ASan | `SharedPtrTest.LockRacesWithLastRelease` |
| T5 | Base/derived/multiple-inheritance/const conversions and the three pointer casts preserve the block and destroy the exact `T`; failed dynamic cast is empty and leaves source alive | `SharedPtrTest.BaseConversionAndExactDestruction` |
| T6 | Raw pointer, plain `new`, stack object, vector element and `std::shared_ptr` do not convert to `sptr`/`wptr`; copying a handle does | compile-time negative suite `SharedPtrTest.FactoryOnlyConstruction` |
| T7 | Over-aligned types and throwing constructors allocate/free correctly; incomplete `T` handle declarations compile | `SharedPtrTest.AlignmentAndExceptionSafety` |
| T8 | `weakThis(object)` works for factory objects, returns empty during construction and for null, and is always available without an opt-in base | `SharedPtrTest.WeakThisFromObject` |
| T9 | Existing legacy `RefCounted` / `intrusive_ptr` tests stay green with the new header present, and no conversion exists between systems | `test_core` legacy suites and `SharedPtrTest.NoLegacyInterop` |
| T10 | Destructor runs at strong zero while weak handles exist; allocation frees at last weak drop; weak handles minted or dropped in the destructor keep the block valid; no leak or use-after-free under ASan/LSan | `SharedPtrTest.DestructionAndReclamation` |
| T11 | Public declarations have Doxygen contracts and the new header builds in `test_core`; repository documentation gates pass | `python3 scripts/check_ai_docs.py --strict`, `python3 scripts/check_design_docs.py`, `python3 scripts/check_public_docs.py` |
| T12 | Handle/block size and noexcept cost budget match the design before migrating a hot type | `SharedPtrTest.CostBudget` |

## 9. Status and Evolution

### 9.1 Current Status

Implemented in `src/base/core/sdk/vine/ptr.hpp` with `tests/test_core/SharedPtrTest.cpp` in `test_core`. The header also carries the existing `raw_ptr<T>` alias. The tree still uses `RefCounted<Derived>` and `intrusive_ptr` for its reference-counted types and `base-weak-reference.md` remains the current design page for that legacy implementation. The legacy family stays in the tree unchanged and frozen; new code and future migration work use the design in this page.

### 9.2 Known Gaps and Backlog

- Migration of consumers is not started: `RenderEngine::self()`, `Window::processEvents()`, `SceneView::setEngine`/`weakRef()` call sites and the residency/registry weak handles still use legacy handles.
- The implementation pins the exact `ControlBlock` / `ControlOps` layout, handle size assertions, alignment cases, incomplete-type declarations and Doxygen contracts in the header and tests.
- Self-weak access requires the exact factory-created pointer: an inherited method called through a non-zero-offset base subobject or any plain object is outside the contract (`P4`, `P15`). Call sites that cannot guarantee the exact pointer keep an explicit owner handle.
- Allocator customization, array forms, aliasing constructors and a death-notification mechanism are deliberately absent; reopen only with a concrete consumer and a costed design (`G8`).
- The `std::make_shared` name collision is a documented cost of the chosen name (`P1`); if it produces a real call-site defect, revisit the name rather than adding hidden conversion or overload tricks.
- No legacy ownership header (`RefCounted.hpp`, `intrusive_ptr.hpp`, `Lease.hpp`) is deleted by this design. The former separate raw-pointer header is folded into `ptr.hpp` like `sptr` / `wptr`; a later change may retire `RefCounted` / `intrusive_ptr` when the last consumer is migrated, and must decide what happens to `base-weak-reference.md` at that point.

### 9.3 Compatibility and Migration

- **Header consolidation**: `ptr.hpp` is the new public pointer header in `base/core`, combining the existing `raw_ptr<T>` alias with the new shared-ownership declarations; the former raw-pointer header is removed and every in-tree include points at `ptr.hpp`. `raw_ptr<T>`'s semantics, the legacy layout, legacy tests and existing public signatures are unchanged. Existing binaries keep using the legacy headers. No graphics/plugin ABI bump is needed for this step; any later change that replaces `intrusive_ptr<T>` in a public graphics/windowing/plugin signature or changes a class layout carries the matching ABI bump and baseline update.
- **Migration order**: the new header and `test_core` suite are landed; migrate new code and low-risk shared types; migrate `RenderEngine`, `Window`, views and backend content handles with their ABI review; then retire the legacy family in a separate batch when no consumer remains.
- **Replacement map**:

| Legacy usage | New usage | Notes |
|---|---|---|
| `intrusive_ptr<T>(new T(...))` / `make_intrusive<T>(...)` | `make_shared<T>(...)` | Factory owns one allocation |
| `intrusive_ptr<T>` / `intrusive_ptr<const T>` | `sptr<T>` / `sptr<const T>` | Same copy/move/cast call sites after migration |
| `weak_intrusive_ptr<T>` | `wptr<T>` | `lock()`/`expired()` keep their meaning |
| `owner.weakRef()` / `object->weakRef()` | `wptr<T>(owner)` / `weakThis(this)` | `weakThis(object)` takes the exact factory-created pointer |
| `intrusive_ptr<T>(this)` keep-alive / `self()` | `weakThis(this).lock()` or an explicit owner handle | Always available for factory objects; no base needed |
| `RefCounted<T>` base | Remove; keep domain bases such as `Object` | `sptr` destroys the exact factory type through ops; no ownership base |
| `useCount()` | `sptr<T>::useCount()` snapshot | Not a reservation; do not gate self-keep on it |
| `std::shared_ptr` / `std::weak_ptr` | Keep outside `sptr`; do not convert | Separate existing vocabulary |

- **Type triage during migration**: types with a real shared-ownership and weak-handle consumer (scene/content objects such as `Node`, `MaterialValues`, `Texture`, `Scene`, `Camera`, `Buffer`, descriptions and engine handles) move to `make_shared` / `sptr` / `wptr`; single-owner business objects (`CollisionObject`, `CameraManipulator`, `Container`, and other non-shared services) move to `unique_ptr`, `raw_ptr` or ordinary values rather than gaining a shared handle. The existing legacy types that were only over-inheriting `RefCounted` do not need a new ownership mechanism at all.
- **Call-site rules**: no `using namespace` in public headers; qualify `vn::make_shared` (or narrow `using vn::make_shared;` in a `.cpp`); keep `raw_ptr`/`T&` for borrowing; do not convert legacy handles to new ones or keep both systems inside one object.
- **Documentation**: this page governs the new system; `base-weak-reference.md` continues to document the frozen legacy implementation until its removal. `docs/guides/` user documentation and `.github/copilot-instructions.md` ownership vocabulary are updated in the migration batches.

## 10. References

### 10.1 Code

- `src/base/core/sdk/vine/ptr.hpp` - pointer header: existing `raw_ptr<T>` alias plus implemented `sptr<T>`, `wptr<T>`, `make_shared<T>`, `weakThis<T>` and the control block.
- `tests/test_core/SharedPtrTest.cpp` - implemented `SharedPtrTest` acceptance suite.
- `src/base/core/sdk/vine/RefCounted.hpp` - legacy `RefCounted<Derived>`, `detail::MonitorBlock`, `weak_intrusive_ptr<T>`; frozen in this design.
- `src/base/core/sdk/vine/intrusive_ptr.hpp` - legacy `intrusive_ptr<T>`, `make_intrusive<T>` and pointer casts; frozen in this design.
- `src/base/core/sdk/vine/Lease.hpp` - liveness-only `Lease<T>`; unchanged.
- `src/base/windowing/src/Window.cpp` - `Window::processEvents()` currently uses `intrusive_ptr<Window>(this)` as a keep-alive guard.
- `src/viz/graphics/src/RenderEngine.cpp` / `src/viz/graphics/sdk/vine/graphics/RenderEngine.hpp` - `RenderEngine::self()` and its host-facing keep-alive rule.
- `src/viz/graphics/src/SceneView.cpp` and residency/registry call sites - current `weakRef()` users that migrate to `wptr` / `weakThis`.
- `tests/test_core/IntrusivePtrTest.cpp`, `tests/test_core/WeakReferenceTest.cpp`, `tests/test_core/LeaseTest.cpp` - legacy behavior that stays green during coexistence.

### 10.2 Documents and ADRs

- `base-weak-reference.md` - the current legacy design of the co-allocated `MonitorBlock`, `weak_intrusive_ptr` and `RefCounted` allocation contract.
- `../decisions/ADR-2026-12-18-a-weak-reference-is-a-monitor-header-before-the-object.md` - the legacy decision record; its rejected-alternative reasoning remains the reference for why legacy handles are intrusive.
- `graphics-threading.md` - the host-facing keep-alive rule (`RenderEngine::self()` context) that `weakThis(this)` must preserve during migration.
- `../backlog/base-core.md` - open item home for later migration work.

### 10.3 External Sources

- `std::shared_ptr` / `std::weak_ptr` control-block model (separate counts, strong-zero destroys and weak-zero frees) and `std::enable_shared_from_this` as prior art for weak self-handle support.
- `std::make_shared` single-allocation construction as prior art for co-allocating the control block with the payload; this design keeps its own public vocabulary and factory-only ownership instead of exposing the standard handles.
- The repository's existing `base-weak-reference.md` analysis of the 2008 Boost weak-`intrusive_ptr` lock race, which carries over to the new block's CAS protocol.
