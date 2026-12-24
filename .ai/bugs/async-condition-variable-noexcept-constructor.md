# Bug: `AsyncConditionVariable` construction terminated on an allocation failure

- **Module**: `src/base/async`
- **Status**: Fixed
- **Files**: `AsyncConditionVariable.hpp`, `tests/test_async/AsyncTest.cpp`

## Symptom

`AsyncConditionVariable` declared its default constructor `noexcept = default` while its shared
state member was initialized with `std::make_shared<detail::ConditionVariableState>()`. Because the
default member initializer runs inside a `noexcept` constructor, an allocation failure during
construction calls `std::terminate` instead of throwing to the caller.

## Root cause

The class used to have no allocated state; when it moved to a shared state so waiters and a
destroyed condition variable cannot outlive each other, the `noexcept` on the constructor and the
member's allocation were not reconciled. A compile-time probe confirmed
`noexcept(AsyncConditionVariable{}) == true`. This is the same defect class fixed for `AsyncQueue`
in `async-queue-noexcept-failures.md`.

## Fix

- Define `AsyncConditionVariable()` explicitly, initializing `state_` with `std::make_shared`
  and without a `noexcept` specification.
- Document the allocation and the possible `std::bad_alloc` on the constructor.
- Remove the now-redundant default member initializer.

## Verification

- `static_assert(!std::is_nothrow_default_constructible_v<async::AsyncConditionVariable>)` in
  `tests/test_async/AsyncTest.cpp` pins the constructor's exception specification.
- Debug `test_async` 212/212; ASan/TSan `test_async` 211/211 excluding the pre-existing Clang 23
  coroutine-parameter cleanup report on `AThrowingMoveFailsThePushInsteadOfTerminating`;
  `test_asyncqt` 2/2.
