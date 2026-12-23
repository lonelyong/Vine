# Bug: `SharedTask` required move assignment from its value type

- **Module**: `src/base/async`
- **Status**: Fixed
- **Files**: `SharedTask.hpp`, `tests/test_async/AsyncTest.cpp`

## Symptom

`SharedTask<T>` failed to compile for a move-constructible value type whose move assignment is deleted, although
the class documentation says the value type only has to be movable and that the cached value is exposed as a
const reference and never copied:

```
error: object of type 'std::optional<M>' cannot be assigned because its copy assignment operator is implicitly deleted
    state->result.value = std::move(value);
```

## Root cause

`runSharedTask()` stored the result through `std::optional<T>::operator=(optional&&)`. That assignment overload
is only enabled when `T` is move-assignable as well as move-constructible, adding a requirement the API never
stated. `Task`, `TaskCompletionSource`, `Generator` and `AsyncQueue` all use `emplace`, which only needs move
construction.

## Impact and verification

- A compile probe with a type that deletes copy and move assignment but default-implements its move constructor
  fails at `SharedTask.hpp:124`; `TaskCompletionSource<M>` and `AsyncQueue<M>` compile with the same type.
- The existing `MoveOnlyValue` tests covered `AsyncQueue` but not `SharedTask`.

## Fix

The cached slot is move-constructed with `state->result.value.emplace(std::move(*value));` inside the existing
catch boundary, so a throwing move still becomes the shared task's exception instead of terminating.

## Verification

- Added `SharedTaskTest.SupportsAMoveOnlyValueWithoutMoveAssignment`, using the existing `MoveOnlyValue`
  (move constructor, deleted move assignment) through `sharedTask()` and a const-reference await.
- `test_async` 211/211 passes; the test compiles only with the fix.
