# core notes

- **Shared ownership is the factory control-block handles `sptr` / `wptr` (2026-12-19)**: `src/base/core/sdk/vine/Ptr.hpp` holds `rptr`, `sptr`, `wptr`, `make_shared` and the casts. No `RefCounted` / `intrusive_ptr` / `weak_intrusive_ptr` / `make_intrusive` / `weakThis` / `weakRef` remains in the tree. `sptr` / `wptr` are 16-byte `{block, T*}` values created only by `vn::make_shared<T>`, copy/move, conversion or cast - a `T*` never converts. Self-keep is a **caller handle parameter**: a method that must keep `this` alive takes `const sptr<T>& self` (`RenderEngine::frame(self)`, `Window::processEvents(window)`) and copies it at entry. `Lease.hpp` is deleted; liveness without ownership is a `wptr` (`expired()` / `lock()`). Design: `.ai/design/base-shared-ownership.md`; ABI: render backend 36u, appfw plugin 42u.
- **`[[nodiscard]]` is a misuse guard, not a tag on every query**: keep it for ownership/resource handles, lock/guard,
  `Task`/awaiter, failure or refusal outcomes, consumed-once values (`release()` / `take()` / `tryPop()`), and
  side-effecting operation success; pure getters/accessors, math/geometry computations, conversions, predicates and
  operators carry none. Rule: `.github/copilot-instructions.md`.
- **Migration traps**: a `doomed` vector of `sptr` keeps a removed pass alive through phase 2 where a borrowed vector did not (`SessionShape` resets each entry after `removePass`); a plugin loaded from two paths in one process hits GNU-unique guards for its inline statics (the second copy's `VN_DECLARE_COMMAND` `AutoRegistrar` is skipped).
- **A type descriptor has exactly one entry point, `vn::Type::obtain()`**: it looks the registry up by
  `typeid`, creates the descriptor when it is missing and returns the registered one otherwise. However
  often one type is asked for (inline copies, a static library linked into several images) it yields one
  `Type*`, so comparing `TypeId` by address still holds (`isKindOf` / `obj_cast` / `EventBus` / the DI
  container all key on it). A descriptor is never destroyed, its constructor is private, and `obtain()`
  is the only way in.
- **Two declaration forms, chosen by where the definition lives**:
  - The definition is entirely in the header (the `Mesh` family, types inside tests) → the inline
    `VN_OBJECT_META(Sub, Parent, ...)`; no export and no extra TU.
  - A class a module exports (`class VN_X_API Name`) → `VN_OBJECT_META_DECL` plus
    `VN_OBJECT_META_IMPL` in that module's `.cpp`, one definition.
  - Interfaces: `VN_DECLARE_INTERFACE(Itf)` in the header (no parent interface) and
    `VN_DEFINE_INTERFACE(Itf, ...)` in the module's `.cpp` (with the parents). The core interfaces are
    all defined in `src/base/core/src/Interfaces.cpp`, and the interface class itself carries
    `VN_CORE_API` (otherwise a consumer gets LNK2019).
- **`Type::implements()` includes the class parent chain**: a derived class inherits its class parents' interfaces,
  so a descriptor lists only the interfaces its own class adds (`Link` lists `IRigidBody`; `INameable` comes from
  `FramedObject`). A descriptor that repeats a parent's interface is a duplicate answer (`G1`).
- Historical trap: `desc()` used to `new Type(...)` directly, and the constructor threw
  `ITEM_ALREADY_EXISTS` on a duplicate - inside the `noexcept` `Object::getType()`, so the result was
  `std::terminate`, exit code 3 and no gtest failure at all. A duplicate registration is not an error any
  more, but **never build a descriptor without going through `obtain()`**.
- **`String::number(value, base = 10)` is the number-to-text factory** (the counterpart of `QString::number`):
  six integer overloads (`int` / `unsigned` / `long` / `unsigned long` / `long long` / `unsigned long long`)
  forward to two 64-bit bodies, so the argument's own type picks the overload and no call narrows. The digits
  come from `std::to_chars` into a 72-byte stack buffer (the longest spelling is 65: a sign plus 64 binary
  digits), and the `ec` check makes a shrunken buffer fail closed rather than truncate. A `base` outside 2..36
  returns an **empty** String, as `QString::number` answers a null string there; a negative value keeps its
  minus sign in every base. There is **no `double` overload on purpose** (`G8`: no consumer needs a rounded
  spelling - `vn::format("{:.3f}", x)` covers the cases that exist). Preferred over
  `String::fromUtf8(std::to_string(x))` everywhere; pins are `StringTest.Number*` (4 cases).
