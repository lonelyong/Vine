# base/core shared ownership: sptr, wptr and make_shared

> **Status**: implemented and migrated: `sptr` / `wptr` are the tree's only shared-ownership vocabulary and the legacy `RefCounted` / `intrusive_ptr` family is deleted
> **Last verified**: 2026-12-19
> **Scope**: the pointer vocabulary and factory-created control-block shared-ownership system in `base/core`: `rptr<T>`, `sptr<T>`, `wptr<T>` and `make_shared<T>()`. `rptr<T>` shares the public `Ptr.hpp` header with `sptr` / `wptr` without changing its non-owning semantics; the design does not change `Lease<T>`, `std::shared_ptr`, or geometry/model value types.
> **Sources**: implemented in `src/base/core/sdk/vine/Ptr.hpp` and `tests/test_core/SharedPtrTest.cpp`; self-keep call sites pass the caller's own handle (`src/base/windowing/sdk/vine/windowing/Window.hpp`, `src/viz/graphics/sdk/vine/graphics/RenderEngine.hpp`).
> **Backlog**: `../backlog/base-core.md`

## 1. Overview

### 1.1 Problem and Background

The tree used to couple object identity and reference counting. A type derived `RefCounted<Derived>`, which supplied class-scope `operator new` / `operator delete` (a co-allocated monitor header before the payload), hidden ADL reference functions, `weakRef()` and `useCount()`. That gave a fast 8-byte `intrusive_ptr` and weak handles reachable from `this`, but it made ownership part of the class contract: an object adopted by `intrusive_ptr` had to be scalar-heap allocated through the mixin, `std::make_shared` and placement allocation were forbidden, and a further-derived type had to keep the mixin at offset zero with an alignment bound.

Two needs did not fit that model. Ordinary classes and business objects that happen to be shared should not have to inherit an ownership base or give up ordinary construction and value semantics. Shared handles should be creatable only by a factory or by copying another handle, so a raw `T*`, a stack object or a `std::vector` element cannot accidentally be adopted.

This design replaces that system with one factory-owned control block and the public names `sptr<T>`, `wptr<T>` and `make_shared<T>()`. The legacy `RefCounted` / `intrusive_ptr` headers and every consumer are migrated and deleted: the tree carries one ownership vocabulary, and a plain `T*` never enters an owning or weak handle.

### 1.2 Goals

- **One allocation per shared object**: `make_shared<T>` allocates a control block and the `T` payload in one block; there is no second heap allocation, and `sizeof(T)` / `alignof(T)` are unchanged because `T` needs no ownership base or counter member.
- **Factory-only ownership**: `make_shared<T>` is the only operation that creates a control block. `sptr<T>` is obtained from the factory, a copy/move, a compatible converting handle or a cast; `wptr<T>` is obtained from an `sptr<T>`, a copy/move or a `lock()` result. No arbitrary raw pointer, `new T` or stack object can enter either handle.
- **Exact destruction without a base requirement**: the control block carries type-erased operations bound to the type passed to `make_shared`, so a `sptr<Base>` converted from a derived handle still destroys the complete `T` with the correct destructor.
- **Ordinary values stay ordinary**: a class managed by `sptr` need not derive anything, override class allocation functions or hide its destructor. A stack, member or vector `T` is a legal plain object, but it cannot be passed where a `sptr<T>` is required.
- **Thread-safe strong and weak counts**: copying and dropping strong handles, copying and dropping weak handles, `lock()`, and the last release/destroy sequence are race-safe with no lock and no allocation on `lock()`.
- **No callback on death**: the strong `1 -> 0` transition destroys the payload and the weak `1 -> 0` transition frees the allocation; no observer list, lock or allocation runs on that path.
- **Self-keep by the caller's handle**: a method that must keep `this` alive across the call takes the caller's own `const sptr<T>& self` parameter; no function converts a `T*` into a handle, and no object carries a weak-self member or base. `RenderEngine` and `Window` use it for their keep-alive guards.
- **One ownership system**: the legacy `RefCounted` / `intrusive_ptr` family is removed, so there is one handle vocabulary and one lifetime protocol in the tree.

### 1.3 Non-goals

- No revival of the deleted `RefCounted` / `intrusive_ptr` family; `sptr` / `wptr` are the only handles, and `Lease<T>` remains the separate liveness-only primitive.
- No conversion or interoperability between `sptr` / `wptr` and `std::shared_ptr` / `std::weak_ptr` / `Lease`.
- No adoption of a stack, member, container, placement-new or plain-`new` object by `sptr` or `wptr`; `sptr` is not a wrapper that remembers an external lifetime.
- No array support (`make_shared<T[]>`), no aliasing constructor, no custom allocator parameter, no death callback and no observer list.
- No `enable_shared_from_this`-style base, per-object weak-self member or `weakThis(T*)` function: a self-keep method takes the caller's handle.
- No change to `rptr<T>`, `Lease<T>`, `std::span`, or the existing `std::shared_ptr<const T>` immutable-value convention.

### 1.4 One-paragraph Conclusion

`make_shared<T>` creates one allocation holding a `detail::ControlBlock` at its base and an aligned `T` after it. The block stores a pointer to a static per-`T` `ControlOps` table, the exact payload address, an atomic strong count started at 1 (owned by the returned handle) and an atomic weak count started at 1 (the allocation's implicit token). `sptr<T>` stores `{block, T*}` (16 bytes on x86-64), `wptr<T>` stores the same pair without keeping the payload alive; no raw-pointer constructor exists. The last strong release destroys the exact `T` through `block->ops->destroy`, then drops the implicit weak token; the last weak drop frees the allocation through `block->ops->deallocate`. `T` inherits nothing, `sizeof(T)` does not change, `lock()` is one CAS, and a method that must keep `this` alive takes the caller's own `const sptr<T>&` handle, with no opt-in base and no extra object bytes. The legacy `RefCounted` / `intrusive_ptr` family is deleted, so `sptr` / `wptr` is the tree's one ownership vocabulary.

## 2. Design Points

### 2.1 A factory-owned control block, not an object base (G1, G5, G12)

- **What it is**: ownership lives in `detail::ControlBlock` created by `make_shared<T>`, not in a `RefCounted<Derived>` base or a counter member of `T`. A managed class can be an ordinary polymorphic or non-polymorphic class with its own bases and constructors.
- **Why**: the object's type states its domain role, not its ownership mechanism; removing the base lets ordinary business types and multiple-inheritance types share ownership through the same mechanism. The factory is the one creation point, so no per-class `operator new` or friend macro is needed to enforce it.
- **Boundary**: only `make_shared<T>` creates a `ControlBlock`; `sptr` and `wptr` only observe or acquire existing blocks. No other ownership base or handle family exists in the tree; `Lease<T>` is a liveness probe, not a handle.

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

### 2.5 Self-keep takes the caller's handle (G1, G4, G8, G10, G11)

- **What it is**: a method that must keep `this` alive for the duration of the call takes the caller's own owning handle as `const sptr<T>& self` (e.g. `RenderEngine::frame(const sptr<RenderEngine>& self)`, `Window::processEvents(const sptr<Window>& self)`, `RenderEngine::passes(const sptr<RenderEngine>& self)`). The callee keeps a local copy of `self` (or builds a `wptr<T>` from it) when it hands out a reference that must not outlive the call.
- **Why**: the caller already owns the object (it made it with `make_shared<T>`), so passing that handle states the lifetime in the signature and keeps raw pointers out of ownership paths (`G4`). A `T*` cannot be promoted to a handle, which removes the "is this pointer a factory object" question entirely; an opt-in base or per-object weak-self member would add bytes or a per-type declaration (`D8`, `D11`).
- **Boundary**: the parameter is the caller's own handle for this object; a caller that holds no handle cannot call such a method (compile-time refusal, `C6`). Inside the call the local copy is what keeps the object alive; the callee must not store it beyond the call unless the stored value is an explicit `wptr<T>`. `lock()` remains the only weak-to-strong operation.

### 2.6 One ownership system (G1, G6, G14)

- **What it is**: `sptr` / `wptr` is the tree's only shared-ownership vocabulary. The legacy `RefCounted` / `intrusive_ptr` headers and their tests are deleted; every former consumer uses `make_shared` / `sptr` / `wptr`. `Lease<T>` remains a separate liveness-only primitive for values with no strong shared owner.
- **Why**: two handle families with different sizes, construction rules and lifetime protocols would be two answers to one question (`G1`) and would force every boundary to say which system it speaks (`G6`). One vocabulary keeps the ownership rule in the header a reader already sees.
- **Boundary**: no object is managed by two ownership systems and there is no conversion path between them. `std::shared_ptr<const T>` stays the immutable shared-value convention; `Lease<T>` stays a probe with no strong count.

### 2.7 Names, namespace and the `std::make_shared` collision rule (G4, G6, G12)

- **What it is**: the public names are `vn::rptr<T>`, `vn::sptr<T>`, `vn::wptr<T>` and `vn::make_shared<T>()` in `src/base/core/sdk/vine/Ptr.hpp`. There is no global alias and no separate factory entry for this system. `sptr` / `wptr` are intentionally short handles; the header and documentation carry their exact contract.
- **Why**: the owner chose these names for concise call sites and parity with familiar shared-pointer vocabulary. The names are shorter than the descriptive alternatives (`D9`), and `vn::make_shared` shares a name with `std::make_shared`; that is a documented trade-off, not an accidental alias.
- **Boundary**: every call site must qualify `vn::make_shared` or use a narrow `using vn::make_shared;` inside one `.cpp`; public headers must not combine `using namespace vn` and `using namespace std`, where unqualified `make_shared<T>` would be ambiguous. The deleted `make_intrusive` spelling is not reintroduced; `make_shared` is the one factory (`P1`).

### 2.8 Handle and block cost (G10)

- **What it is**: a shared object uses one allocation (a 24-byte `ControlBlock` before the aligned payload) and the handle is 16 bytes (`block`, `T*`) against the deleted intrusive pointer's 8 bytes (`T*` only). Every strong operation loads the block pointer already held in the handle, and the last strong release adds one indirect call through `ops->destroy` and the last weak release one through `ops->deallocate`.
- **Why**: the extra handle word pays for arbitrary base-pointer conversion, a stored payload address for correct most-derived destruction and weak `lock()` without compile-time offset assumptions. The design accepts this cost in exchange for removing the base, class-scope allocation and offset-zero constraints; a block-only layout (`D2`) would recover 8 bytes by giving those properties up.
- **Boundary**: the implementation measures handle size, allocation layout and strong/weak costs in the cost-budget test; a measured hot path that misses its budget is revisited with numbers, not by adding a second handle system (`P9`).

### 2.9 Spelled at the use site, with no per-type alias (G1, G4, G6)

- **What it is**: a public signature spells `sptr<T>`, `sptr<const T>`, `wptr<T>` or `rptr<T>` itself. No `using FooPtr = sptr<Foo>;` shorthand is declared in a public SDK header and no macro replaces the deleted `VN_DEFINE_PTR` generator.
- **Why**: the template spelling states ownership and constness in the declaration; a per-type alias hides which handle it is (`UserIOPtr` was a `rptr`, `GeometryDescriptionPtr` a `sptr<const ...>`) so a reader had to open the alias to learn the lifetime (`G4`). It was also a second spelling of one type (`G1`), duplicated in every header that only forward-declared the class (`ShaderProgramPtr` lived in four), while a generator macro would hide the declaration from the gates and the reader (`G12`). `scripts/check_api_style.py` rule E refuses a new `XxxPtr` alias in a graphics SDK header.
- **Boundary**: signatures and the public vocabulary; a nested alias inside a `detail` mechanism (`detail::DescriptionCache::Ptr`) is not part of the public surface. Rejected: a macro generating Shared/Weak/Const variants (`D13`) - no consumer for public weak/const aliases (`G8`), and the mainstream practice spells the template directly.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | `make_shared<T>` factory and allocation | Creates one allocation containing the control block and aligned `T`, initializes counts and ops, publishes the payload, returns the first owning handle | implemented |
| F2 | `sptr<T>` strong handle | `{block,T*}` owning handle with copy/move, converting and cast operations, no raw-pointer constructor | implemented |
| F3 | `wptr<T>` weak handle | `{block,T*}` non-owning handle with `lock()`, `expired()` and no dereference or raw escape | implemented |
| F4 | Control block destruction and reclamation | Type-erased exact-`T` destroy at strong zero; aligned deallocation at weak zero | implemented |
| F5 | Factory-only construction contract | Plain stack/heap/vector objects remain ordinary values and cannot enter a handle | implemented |
| F6 | Self-keep through the caller's handle | A method that must keep `this` alive takes `const sptr<T>& self`; no raw-pointer-to-handle lookup and no per-object bytes | implemented |
| F7 | One ownership vocabulary | Every in-tree shared type uses `sptr` / `wptr`; the legacy `RefCounted` / `intrusive_ptr` family is deleted | implemented |

### 3.2 F1 `make_shared<T>` factory and allocation

- **Behaviour**: `make_shared<T>(args...)` allocates `offset + sizeof(T)` bytes through the matching global allocation function, with the maximum alignment of the block and `T`; constructs `ControlBlock` at the base with `ops` for `T`, `strong = 1` and `weak = 1`; constructs `T` in place at the aligned payload address; publishes `block->object` after construction; and returns `sptr<T>` adopting the initial strong count without an extra atomic increment. If `T` construction throws, the allocation is freed without invoking `T`'s destructor and `block->object` never becomes published.
- **Constraints**: `C1`, `C5`, `C9`.
- **Requirements**: `R1`, `R2`, `R5`.
- **Acceptance**: `T1`, `T7`.
- **Caveats**: `P11`, `P13`.

### 3.3 F2 `sptr<T>` strong handle

- **Behaviour**: `sptr<T>` is default/null-constructible, copyable and movable, and converts from `sptr<U>` when `U*` is convertible to `T*` (including base and const conversion); `static_pointer_cast`, `dynamic_pointer_cast` and `const_pointer_cast` preserve the block and adjust the stored pointer; `dynamic_pointer_cast` yields an empty handle on failure. It exposes `get()`, `operator->`, `operator*`, `operator bool`, `hasValue()`, `useCount()` (a snapshot query), `reset()` and `swap()`. Copy adds one strong reference; destruction releases one; the last release runs the F4 path. It has no constructor from `T*`, no `release()` and no conversion to `std::shared_ptr`.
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

- **Behaviour**: the only way to create a shared object is `make_shared<T>`; the only way to obtain `sptr<T>` is the factory, copy/move, a compatible conversion or `lock()`; the only way to obtain `wptr<T>` is a strong handle, a compatible weak copy/conversion or `wptr` copy/move. There is no public constructor accepting `T*`, `std::shared_ptr<T>` or a null-with-block state. A plain `T` on the stack, as a member, in a `std::vector`, or from plain `new` remains an ordinary value; no API converts it to `sptr<T>`.
- **Constraints**: `C4`, `C5`, `C6`.
- **Requirements**: `R6`, `R9`.
- **Acceptance**: `T6`, `T9`.
- **Caveats**: `P2`, `P9`, `P15`.
- **Status note**: the type itself is not restricted; only the existence of a handle is restricted to the factory and copies.

### 3.7 F6 Self-keep through the caller's handle

- **Behaviour**: a method that must keep its object alive across the call takes the caller's own `const sptr<T>& self`. The callee copies `self` for the call (or builds a `wptr<T>` from it when it hands out a weak reference) and drops the copy on return. No function builds a handle from a `T*`, so there is no `weakThis`, no `enable_shared_from_this` base and no per-object storage.
- **Constraints**: `C6`.
- **Requirements**: `R7`.
- **Acceptance**: `T8`.
- **Caveats**: `P4`, `P10`, `P15`.

### 3.8 F7 One ownership vocabulary

- **Behaviour**: `sptr<T>`, `wptr<T>`, `make_shared<T>()` and the pointer casts live in `src/base/core/sdk/vine/Ptr.hpp` together with `rptr<T>`. The legacy `RefCounted<T>`, `intrusive_ptr<T>`, `weak_intrusive_ptr<T>` and `make_intrusive<T>` headers are deleted and no conversion exists to the current handles; `Lease<T>` remains the separate liveness-only primitive.
- **Constraints**: `C11`.
- **Requirements**: `R9`.
- **Acceptance**: `T9`.
- **Caveats**: `P9`.

## 4. Public Interface

### 4.1 New public types and operations

| Interface | Contract | Notes |
|---|---|---|
| `sptr<T>` | Owning handle `{block, T*}`; copy/move, compatible conversions and casts; `get`, `operator->`, `operator*`, `operator bool`, `hasValue`, `useCount`, `reset`, `swap`; no raw constructor | Implemented in `src/base/core/sdk/vine/Ptr.hpp`; 16 bytes on x86-64 |
| `wptr<T>` | Weak handle `{block, T*}`; from `sptr<T>` / compatible weak; `lock()`, `expired()`, `reset()`, `swap()`; no raw access | Implemented in `Ptr.hpp`; 16 bytes on x86-64 |
| `make_shared<T>` | Factory template `make_shared<T>(Args&&...)` returning `sptr<T>` from one allocation | Sole owning creation entry; no array/custom allocator overload |
| `static_pointer_cast` | Returns a new `sptr<T>` sharing the block with `static_cast<T*>(p)` | Same family of free functions as the legacy pointer casts |
| `dynamic_pointer_cast` | Returns a new `sptr<T>` sharing the block, or empty when the dynamic cast fails | Does not destroy or alter the source handle |
| `const_pointer_cast` | Returns a new `sptr<T>` sharing the block with a const-adjusted pointer | Preserves the control block |

### 4.2 Adjacent existing ownership interfaces (unchanged)

| Interface | Contract | Notes |
|---|---|---|
| `rptr<T>` | Non-owning borrow (`T*`); no lifetime extension | Declared in `Ptr.hpp`; unchanged semantics and borrow spelling |
| `Lease<T>` | Liveness-only borrowed handle over a cell; no upgrade | Unchanged; separate primitive |
| `std::shared_ptr<const T>` | Immutable shared value convention where an immutable shared value is the boundary type | Not interchanged with `sptr`; no public mutable `std::shared_ptr` is added |

### 4.3 Intended declaration shape

The header declares the names and ownership relationships below; the full contracts and Doxygen blocks live in `src/base/core/sdk/vine/Ptr.hpp`:

```cpp
namespace vn {

template <class T> using rptr = T*;

template <class T> class sptr;
template <class T> class wptr;

template <class T, class... Args>
sptr<T> make_shared(Args&&... args);

template <class T, class U>
sptr<T> static_pointer_cast(const sptr<U>& source) noexcept;
template <class T, class U>
sptr<T> dynamic_pointer_cast(const sptr<U>& source);
template <class T, class U>
sptr<T> const_pointer_cast(const sptr<U>& source) noexcept;

} // namespace vn
```

`make_shared` is the only declaration that allocates a block; the casts only observe an existing block, and `lock()` is the only weak-to-strong operation. The API avoids mechanical `[[nodiscard]]`: the header states in prose when a returned handle must be kept (`P3`), rather than warning on every query.

### 4.4 Ownership vocabulary after migration

| Spelling | Meaning | Status in this design |
|---|---|---|
| `sptr<T>` | Shared, owning, factory-created handle; keeps the object alive | The tree's shared-ownership vocabulary |
| `wptr<T>` | Weak observer of an `sptr`-managed object; upgrade only through `lock()` | The tree's weak vocabulary |
| `rptr<T>` | Borrowed non-owning pointer, valid for the call or documented scope | Existing, unchanged |
| `std::shared_ptr<const T>` | Immutable shared value in a boundary that already uses it | Existing; not a synonym for `sptr` |
| `Lease<T>` | Liveness-only probe with no strong count | Existing; unchanged |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

| # | Constraint |
|---|---|
| C1 | The `ControlBlock` is at the start of the same allocation as the payload, with the payload aligned after it; `ops` and `object` are immutable after factory publication; the block's lifetime strictly contains the payload's lifetime. |
| C2 | Initial counts are `strong = 1` and `weak = 1` (the returned handle owns the strong count and the allocation owns the implicit weak token). Only a strong `1 -> 0` transition destroys the payload, exactly once on the releasing thread; only a weak `1 -> 0` transition deallocates, exactly once; zero is absorbing for `lock()`. |
| C3 | Both handles store a `ControlBlock*` and a `T*`; a null handle has both null. `T*` may name an adjusted base subobject; `block->object` always names the exact object passed to `make_shared<T>`; conversions adjust only `T*` and never change the block. |
| C4 | There is no public raw-pointer constructor or adoption path. `sptr` comes only from `make_shared`, copy/move, a compatible `sptr` conversion or a pointer cast; `wptr` comes only from `sptr`/`wptr` copy or conversion; `lock()` is the only weak-to-strong acquisition. |
| C5 | `make_shared<T>` accepts one non-array complete object type with constructor/destructor accessible to the factory; it allocates one block through the matching global allocation function (including alignment forms), does not require any base or class-scope allocation function, publishes `block->object` after construction and before returning the handle, and frees the block without calling `~T` if construction throws. No custom allocator parameter or hook exists in this round. |
| C6 | A method that must keep `this` alive for its call takes the caller's own `const sptr<T>& self`; no function converts a `T*` into `sptr` or `wptr`, and no `weakThis` / `enable_shared_from_this` API exists. A caller without a handle cannot call such a method (compile-time refusal). |
| C7 | Strong/weak counts are 32-bit atomics; overflow is outside the contract. Separate handle objects are thread-safe; concurrent access to one handle object needs external synchronization. Atomically, strong copy is relaxed add, strong release is `acq_rel`, weak copy is relaxed add, weak release is `acq_rel`, `lock()` success is acquire and failure is relaxed, and `expired()` is relaxed. |
| C8 | `useCount()` and `expired()` are snapshots, not reservations; only `lock()` returns a handle that keeps an object alive, and the caller must keep that handle while using the object. |
| C9 | A handle declaration, copy, move, assignment, destruction, `reset`, `swap`, `expired` and `lock` work with an incomplete `T`; `make_shared<T>`, dereference and pointer conversions that need the compared types require complete types. |
| C10 | The destruction path invokes no callback, takes no lock and performs no allocation beyond the object's own destructor semantics; weak handles may outlive the payload and keep only its allocation bytes, not its lifetime. |
| C11 | The legacy `RefCounted` / `intrusive_ptr` / `weak_intrusive_ptr` / `make_intrusive` family does not exist in the tree; `sptr` / `wptr` are the only handles and `Lease<T>` remains the separate liveness-only primitive. |

### 5.2 Requirements

| # | Requirement |
|---|---|
| R1 | A shared object's block and payload occupy exactly one allocation; construction performs no second allocation and no strong-count atomic RMW for the initial returned handle. |
| R2 | `sizeof(T)` and `alignof(T)` equal the values without any ownership base; the control block adds only allocation-header bytes before the aligned payload. |
| R3 | `lock()` racing the last strong release returns either empty or an owning handle whose object remains alive; no dangling pointer, no resurrection once zero is observed. |
| R4 | Destroying through a base-typed handle destroys the exact `T` created by the factory, including multiple-inheritance/non-zero-offset objects and types without a virtual destructor; deallocation uses matching alignment. |
| R5 | Over-aligned types and a throwing `T` constructor allocate/free through matching forms; a throwing constructor leaks no block and never invokes `~T`. |
| R6 | Raw pointers, plain-`new` objects, stack objects, vector elements and `std::shared_ptr` values cannot be passed where `sptr<T>`/`wptr<T>` is expected; the refusal is a compile error, not a runtime convention. |
| R7 | A method that needs the object alive across its call takes the caller's own `const sptr<T>& self`; no base, per-type opt-in or per-object weak-self storage is required, and a call holding that handle cannot observe the object destroyed mid-call. |
| R8 | The last strong release runs the payload destructor exactly once even while weak handles exist; the last weak release frees once; ASan/LSan find no leak and no use-after-free. |
| R9 | Every in-tree shared type uses `sptr` / `wptr`; no `intrusive_ptr`, `weak_intrusive_ptr`, `make_intrusive` or `RefCounted` derivation remains, and no conversion to `std::shared_ptr` / `std::weak_ptr` / `Lease` exists. |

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
| N8 | No function derives a control block from a `T*`: a `wptr` is made from an existing `sptr` (or a copy/lock), and no per-object weak-self state exists. |

## 6. Caveats and Traps

### 6.1 Failure modes and their preventions

| # | Trap | How it fails | How to detect | How to prevent |
|---|---|---|---|---|
| P1 | Unqualified `make_shared<T>` with both `vn` and `std` namespaces imported | The call is ambiguous or resolves to `std::make_shared`, returning a different type; headers that use both namespaces fail at parse or type-check time | Compile error naming `make_shared`, or a static_assert that the result is `sptr<T>` | Qualify `vn::make_shared<T>` at every call site; use a narrow `using vn::make_shared;` only in a `.cpp`; never combine `using namespace vn` and `using namespace std` in a public header |
| P2 | Trying to adopt a stack, member, vector or plain-`new` object | No `sptr<T>(T*)` overload exists; the program fails to compile; trying to cast around it must not be offered | Compile-time negative tests; code review of construction sites | Use `make_shared<T>` for shared objects; keep plain objects as values and pass them by reference/`rptr` where borrowing is enough |
| P3 | Treating `expired() == false` as a reservation | The last strong handle can drop immediately after the check; a raw pointer kept beside it dangles | ASan/TSan stress failures; review of check-then-use call sites | Always call `lock()` at the decision point; keep the returned `sptr` while using the object |
| P4 | Trying to turn a `T*` (`this` or another pointer) into a handle | No conversion exists; the program fails to compile, and adding a cast around it would adopt an object with no control block | Compile error at the call site | Pass the caller's own `const sptr<T>& self` where a self-keep guard is needed; otherwise keep `rptr<T>` and do not claim ownership (`C6`) |
| P5 | Converting a handle to a base pointer and passing it where exact-`T` destroy is expected | The handle's `T*` is base-adjusted, so destroying through it would be wrong if used as the destroy address | ASan/UBSan detections in multiple-inheritance tests; incorrect destructor order | `ops->destroy` always receives `block->object`, never the handle's `T*`; preserve the block in every cast; add a multiple-inheritance destructor-order test |
| P6 | Dropping the implicit weak token too early or destroying twice | The last weak handle can free the block while `~T` is still running, or two threads can call destroy | ASan use-after-free in the destructor; double-destroy counter in tests | Perform strong `1 -> 0` destroy before the implicit weak decrement; use `fetch_sub(acq_rel)` and act only on the returned old value 1; stress the strong/weak race |
| P7 | A `T` destructor that drops or mints weak handles | If the implicit token were already gone, dropping the last weak handle would free the block inside `~T`; if weak self is dropped, the block must stay alive | ASan/UBSan failure when a member `wptr` is destroyed during `~T` | Keep the implicit weak token until `ops->destroy` returns; document that `lock()` during destruction returns empty; test a member weak handle and a weak minted in the destructor |
| P8 | Retaining a weak handle to a type with large inline data | `~T` has run, but the allocation bytes stay until the last weak handle drops; memory profile can look like a leak | Allocation counter or heap profile showing payload bytes alive after destroy | Keep large buffers out of line as in `Buffer` / `Image`, or release weak handles promptly; use `Lease` when only liveness is needed |
| P9 | Assuming the handle is 8 bytes or a pointer-sized ABI | A `sptr` / `wptr` is 16 bytes (`block`, `T*`); a module or buffer erasing it to `T*` corrupts the block pointer | ABI-size static_asserts and the cost-budget test (`T12`); a plugin compiled against the old headers is refused by the ABI handshake | Put the handle in the frozen ABI contract (`VN_RENDER_BACKEND_ABI_VERSION` / `VN_APPFW_PLUGIN_ABI_VERSION`) and rebuild modules on a change; never cast a handle to `T*` |
| P10 | Calling a self-keep method from a context that holds no owning handle | There is no `T*` overload to reach; an empty `sptr` passed as `self` gives no guard and the call's lifetime is not protected | Compile error for a `T*`, or a null `self` the callee should reject in debug | Keep one owning `sptr` at the caller that drives the call; pass that handle as `self` |
| P11 | 32-bit count overflow | Counters wrap, causing premature destroy or free | Impractical to hit; a debug assertion can check the old value before increment | Keep 32-bit counts out of contract; do not add a branch to the strong copy path |
| P12 | Using `dynamic_pointer_cast` failure as a destroy/ownership transfer | A failed cast returns an empty handle while the source still owns the object; treating the empty result as a move loses the source | Test observes source still alive after failed cast and object destroyed only when source drops | Cast is a query returning a new handle; keep the source handle; only `reset()`/drop releases ownership |
| P13 | `make_shared<T>` with an incomplete type, private constructor/destructor or throwing destructor | Incomplete type fails at `sizeof(T)`/ops instantiation; inaccessible ctor/dtor fails at factory instantiation; a throwing destructor in the destroy path cannot be recovered | Compile errors at the factory; ASan/terminate on throwing destructor | Keep handle declarations incomplete-friendly; make `make_shared` a friend only where a type needs private construction; keep destructors non-throwing |
| P14 | Concurrent mutation of one handle object | Copy assignment on the same `sptr`/`wptr` object from two threads is a data race even though counts are atomic | TSan reports on the handle object, not the counter | Treat each handle as a non-atomic value; give each thread its own copy or external synchronization |
| P15 | Storing a borrowed `wptr` made from `self` past the call, or keeping `self` as a member | A stored `sptr` extends the object's lifetime and can create a reference cycle | Leak/LSan report or a cycle in a shutdown path | Store a `wptr<T>` for observation, never a `sptr` copy of `self`; keep the owning handle with the caller |

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Keep `RefCounted<Derived>` as the base behind the new pointer or alias `sptr` to legacy `intrusive_ptr` | Keeps the inheritance/class-scope-allocation/offset-zero restrictions and cannot share ordinary types (`G1`, `G5`, `G12`) | - |
| D2 | Store only `ControlBlock*` in an 8-byte handle | Loses the adjusted `T*` for base subobjects and weak `lock()`; forces offset-zero or restricted conversions (`G4`, `G10`) | - |
| D3 | Allocate a separate control block or wrap `std::shared_ptr` as the public type | A separate block adds a second allocation; a `std::shared_ptr` wrapper brings a foreign vocabulary and raw/shared interop the factory-only rule rejects (`G1`, `G6`, `G10`) | - |
| D4 | Keep a public `T*` constructor or an adopt-this path | Reintroduces accidental adoption of a plain object into a strong handle; factory-only handles keep creation closed (`G4`, `G11`) | - |
| D5 | Allow stack/member/vector objects as shared owners through a no-op deleter or hidden header lookup | Cannot guarantee lifetime; a non-factory object has no block; keep plain values and shared objects disjoint (`G4`, `G11`) | - |
| D6 | Put a virtual destructor/deallocate vtable on every control block | Per-object vtable cost and RTTI coupling; a static per-`T` `ControlOps` table plus immutable `object` gives the same exact destruction without a per-object vptr (`G10`) | - |
| D7 | Add a custom allocator parameter or hook now | No consumer today; `make_shared` can be extended without changing handles if a real allocator consumer appears (`G8`) | - |
| D8 | Make every `sptr` type carry a weak-self base or member | Adds a base and bytes to every object; self-keep takes the caller's own handle, which costs nothing (`G8`, `G10`, `G14`) | - |
| D9 | Use the longer names `shared_ref` / `weak_ref` / `make_shared_ref` | More descriptive, but the owner chose `sptr` / `wptr` / `make_shared` for concise call sites; the collision and naming debt are documented and tested (`G4`, `G12`) | - |
| D10 | Keep the legacy `RefCounted` / `intrusive_ptr` family alongside `sptr` / `wptr` | Two spellings for one ownership concept and two lifetime protocols to maintain; the whole tree migrated and the legacy headers are deleted (`G1`, `G6`, `G14`) | - |
| D11 | Recover the control block from `this` (`weakThis(T*)`) so a self-keep method needs no signature change | A `T*` cannot prove it names a factory object, so the lookup would turn the raw-pointer spelling into an ownership path and put a non-zero-offset base or plain object outside the contract; the caller's own `self` handle is explicit and total (`G4`, `G11`) | - |
| D12 | Support arrays, aliasing constructors or a `std::weak_ptr` conversion in the first round | No consumer today; array and aliasing semantics complicate the factory-only contract and would be designed when a consumer exists (`G8`) | - |
| D13 | Generate per-type pointer aliases (`FooPtr` / `FooSharedPtr` / `FooWeakPtr` / `FooConstPtr`) by macro | A per-type alias hides which handle it is and whether it is const, duplicates across forward-declaration sites, and a weak/const family has no public consumer today (`G1`, `G4`, `G8`, `G12`) | - |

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
| T8 | A method that takes the caller's `const sptr<T>& self` stays alive for the call even when the handler drops the last reference | `WindowTest.TheOwnerMayReleaseTheWindowFromASignalHandler` |
| T9 | The legacy headers and tests are gone and no legacy handle token remains; every shared type compiles on `sptr` / `wptr` | `test_core` / `test_graphics` / `test_vk` green; `grep -r 'intrusive_ptr\|RefCounted' src tests` empty |
| T10 | Destructor runs at strong zero while weak handles exist; allocation frees at last weak drop; weak handles minted or dropped in the destructor keep the block valid; no leak or use-after-free under ASan/LSan | `SharedPtrTest.DestructionAndReclamation` |
| T11 | Public declarations have Doxygen contracts and the new header builds in `test_core`; repository documentation gates pass | `python3 scripts/check_ai_docs.py --strict`, `python3 scripts/check_design_docs.py`, `python3 scripts/check_public_docs.py` |
| T12 | Handle/block size and noexcept cost budget match the design before migrating a hot type | `SharedPtrTest.CostBudget` |

## 9. Status and Evolution

### 9.1 Current Status

Implemented in `src/base/core/sdk/vine/Ptr.hpp` with `tests/test_core/SharedPtrTest.cpp` in `test_core`. The migration is complete: every in-tree shared type uses `make_shared` / `sptr` / `wptr`, the legacy `RefCounted` / `intrusive_ptr` headers and tests are deleted, and the two ABI contracts were bumped for the handle layout and signature change (`VN_RENDER_BACKEND_ABI_VERSION` 32u, `VN_APPFW_PLUGIN_ABI_VERSION` 42u); the render-backend revision moved to 33u when the mechanical `[[nodiscard]]` markers were removed from the contract declarations.

### 9.2 Known Gaps and Backlog

- The implementation pins the exact `ControlBlock` / `ControlOps` layout, handle size assertions, alignment cases, incomplete-type declarations and Doxygen contracts in the header and tests.
- Self-keep takes the caller's own `sptr<T>` (`const sptr<T>& self`); a caller holding only a `T*` has no handle to pass and cannot call such a method (`P4`, `P10`).
- Allocator customization, array forms, aliasing constructors and a death-notification mechanism are deliberately absent; reopen only with a concrete consumer and a costed design (`G8`).
- The `std::make_shared` name collision is a documented cost of the chosen name (`P1`); if it produces a real call-site defect, revisit the name rather than adding hidden conversion or overload tricks.
- `Lease<T>` remains the separate liveness-only primitive; it is not a handle and never upgrades.

### 9.3 Compatibility and Migration

- **Header**: `Ptr.hpp` is the public pointer header in `base/core`, combining the `rptr<T>` alias with the shared-ownership declarations. `rptr<T>`'s semantics are unchanged; a `sptr` / `wptr` is a 16-byte value and every public signature that holds one carries the matching ABI revision (`VN_RENDER_BACKEND_ABI_VERSION` 32u, `VN_APPFW_PLUGIN_ABI_VERSION` 42u).
- **Completed migration**: every `RefCounted<Derived>` base was removed (domain bases such as `Object` stay); every `intrusive_ptr` / `weak_intrusive_ptr` became `sptr` / `wptr`; every `make_intrusive<T>(...)` / `new T` factory became `vn::make_shared<T>(...)`; every `this`-based keep-alive guard became a caller handle parameter (`const sptr<T>& self`).
- **Replacement map**:

| Former usage | Current usage | Notes |
|---|---|---|
| `make_intrusive<T>(...)` / new T in a handle | `make_shared<T>(...)` | Factory owns one allocation |
| `intrusive_ptr<T>` / `intrusive_ptr<const T>` | `sptr<T>` / `sptr<const T>` | Copy/move/cast call sites carry over |
| `weak_intrusive_ptr<T>` | `wptr<T>` | `lock()`/`expired()` keep their meaning |
| `owner.weakRef()` / `object->weakRef()` | `wptr<T>(owner)` or a `const sptr<T>& self` parameter | A handle is made from a handle, never from a `T*` |
| `RefCounted<T>` base | Removed; domain bases such as `Object` stay | `sptr` destroys the exact factory type through ops |
| `useCount()` | `sptr<T>::useCount()` snapshot | Not a reservation |
| `std::shared_ptr` / `std::weak_ptr` | Keep outside `sptr`; do not convert | Separate existing vocabulary |

- **Call-site rules**: no `using namespace` in public headers; qualify `vn::make_shared` (or narrow `using vn::make_shared;` in a `.cpp`); keep `rptr`/`T&` for borrowing; pass the caller's own `sptr` where a lifetime guard or weak reference is needed - a raw pointer parameter never becomes a handle.
- **Documentation**: this page governs the tree's ownership system; `.github/copilot-instructions.md` states the vocabulary and the `self`-handle rule.

## 10. References

### 10.1 Code

- `src/base/core/sdk/vine/Ptr.hpp` - pointer header: `rptr<T>` alias, `sptr<T>`, `wptr<T>`, `make_shared<T>`, the pointer casts and the control block.
- `tests/test_core/SharedPtrTest.cpp` - `SharedPtrTest` acceptance suite.
- `src/base/core/sdk/vine/Lease.hpp` - liveness-only `Lease<T>`; unchanged.
- `src/base/windowing/sdk/vine/windowing/Window.hpp` / `src/base/windowing/src/Window.cpp` - `Window::processEvents(const sptr<Window>& self)`, the keep-alive-by-caller-handle site.
- `tests/test_windowing/WindowTest.cpp` - `WindowTest.TheOwnerMayReleaseTheWindowFromASignalHandler`, the self-handle witness.
- `src/viz/graphics/sdk/vine/graphics/RenderEngine.hpp` / `src/viz/graphics/src/RenderEngine.cpp` - the graphics `self`-handle keep-alive rule.
- `src/viz/graphics/src/SessionShape.cpp` and the backend content tables - `wptr` users.
- `tests/test_core/LeaseTest.cpp` - the liveness-only primitive's suite.

### 10.2 Documents and ADRs

- `graphics-threading.md` - the host-facing keep-alive rule (`RenderEngine` `self` handle).
- `../backlog/base-core.md` - open item home.

### 10.3 External Sources

- `std::shared_ptr` / `std::weak_ptr` control-block model (separate counts, strong-zero destroys and weak-zero frees) as prior art for the control block and `lock()`.
- `std::make_shared` single-allocation construction as prior art for co-allocating the control block with the payload; this design keeps its own public vocabulary and factory-only ownership instead of exposing the standard handles.
- The 2008 boost-users weak-`intrusive_ptr` lock-race discussion, which the `lock()` CAS protocol answers.
