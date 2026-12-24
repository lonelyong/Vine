# async review 6: one handle word, one state word, and a contract in the helper name

> **Status**: draft, non-authoritative - a working record. The changes below landed in the same
> batch; the normative text is `.ai/design/async-design.md` §2.21.
> **Last verified**: 2026-12-24, tree `fef27feb` plus the review-5 and review-6 batches.
> **Scope**: `src/base/async/sdk/vine/async/**` (35 headers), against `.ai/design/async-design.md`,
> `.ai/memory/async.md` and reviews 1-5.
> **Sources**: `AsyncSemaphore.hpp`, `AsyncMutex.hpp`, `AsyncReaderWriterLock.hpp`, `AsyncQueue.hpp`,
> `TaskCompletionSource.hpp`, `ThreadPoolScheduler.hpp`, `Task.hpp`, `Generator.hpp`, `WithTimeout.hpp`,
> `detail/ResumeClaim.hpp`, `detail/BlockingDrive.hpp`.

## 1. Why this round

Reviews 3-5 fixed lifetime, value-boundary and exception-specification defects. This final pass reads
the same module for structural and naming drift: one concept spelled two ways, an internal helper whose
name hid a preconditions, an owning wrapper that exposed its handle while every sibling kept it private,
and access-specifier noise. Every change is internal or documentation-level; no public signature,
layout or behavior changes.

## 2. Findings and changes

### R1 (low, naming): awaiter coroutine handles were spelled two ways

- **Where**: `AsyncSemaphore::AcquireAwaiter`, `AsyncMutex::LockAwaiter`,
  `AsyncReaderWriterLock::ReaderAwaiter`/`WriterAwaiter` and `detail::ResumeClaim` used `waiter_`;
  `SharedTaskAwaiter`, `TaskCompletionSourceAwaiter`, `QueuePopAwaiter`, `QueuePushAwaiter`,
  `AsyncManualResetEvent::Awaiter` and `ConditionVariableAwaiter` used `handle_`.
- **Fix**: all of them use `handle_`. Role-named slots keep their more specific names (`ParkAwaiter::driver_`,
  `TaskPromiseBase::continuation`); they describe a role, not a second spelling of the same field.
- **Docs**: design §2.1's field list and new §2.21 updated.

### R2 (low, naming): `TaskCompletionSourceBase` called its shared state `impl_`

- **Where**: `TaskCompletionSourceBase::impl_`, and the derived `setResult()`/`trySetResult()` accesses.
- **Why**: the member is a `std::shared_ptr<TaskCompletionSourceState<T>>`, not an opaque PImpl;
  every other state-owning primitive in the module names its shared state `state_` (`AsyncLatch`,
  `AsyncConditionVariable`, `AsyncQueue`, `Scope`, `SharedTask`, the task awaiters).
- **Fix**: `impl_` -> `state_` (protected base member and derived `this->state_` accesses).

### R3 (low, structure): `ThreadPoolScheduler` stored a nullable pointer for a required reference

- **Where**: `ThreadPoolScheduler` had `vn::ThreadPool* pool_{ nullptr }` while its only constructor
  took `vn::ThreadPool&` and no default constructor existed.
- **Fix**: the member is `vn::ThreadPool& pool_`, matching `ScheduleAwaiter::pool_`. The pool is a
  construction-time requirement, so the type no longer carries an impossible null state.
- **Docs**: new field note states the lifetime requirement.

### R4 (low, naming): lock-required helpers omitted `Locked`

- **Where**: `AsyncReaderWriterLock::dequeueReader()` and `AsyncQueueState::takeFrom()` require the
  caller to hold the mutex, but every other lock-required helper in the module ends in `Locked`
  (`tryAcquireLocked`, `tryAcquireReaderLocked`, `tryAcquireWriterLocked`, `takeWaitersLocked`,
  `takeWaiterLocked`, `enqueueLocked`, `ensureWorkerLocked`).
- **Fix**: rename to `dequeueReaderLocked()` and `takeFromLocked()`. The declaration, definition,
  callers and the design references (§2.13, §2.17, §6.5, §2.21) follow.

### R5 (low, structure/naming): `WaitTask` exposed its handle publicly

- **Where**: `detail::WaitTask` had a public `handle` field that `driveBlocking()` wrote
  (`driver.handle.promise().event`, `driver.handle.resume()`) while `Task`, `WhenChild`,
  `WhenAnyChild` and `Generator` all keep their frame handle private as `handle_`.
- **Fix**: `handle_` is private; `WaitTask` provides `start(const std::shared_ptr<WaitEvent>&)` to
  store the event and resume the frame, and `promise()` for the drive to read the exception/result.
  `driveBlocking` uses those two operations. No behavior changes.

### R6 (low, naming): constructor parameters carried field-style underscores

- **Where**: `WakePeerAwaiter::HandOff`'s constructor took `state_` / `kind_` and its docs named
  `@param state_` / `@param kind_`; the public struct fields are `state` / `kind`, so the trailing
  underscores looked like fields in parameter position.
- **Fix**: parameters and `@param` names become `queue_state` / `peer_kind`; initialization is
  unchanged.

### R7 (low, layout): repeated `public:` blocks without an access change

- **Where**: `Task` had three consecutive `public:` labels (types, lifecycle/result, `Awaiter`) and
  `Generator` had three around `promise_type`, `iterator` and the generator surface.
- **Fix**: remove the redundant labels so each class has one public block followed by its private
  block. No member order or access changes.

### R8 (low, doc consistency): the no-option `withTimeout` still described the old cancellation wording

- **Where**: `WithTimeout.hpp`'s `withTimeout(Task<T>, milliseconds)` comment still said the task was
  destroyed "cooperative cancellation via structured concurrency", while the options sibling (fixed in
  review 5) states the default `CancelPolicy::Destroy`.
- **Fix**: align the comment with the default `Destroy` policy; no code change.

## 3. Checked and cleared

- Public headers and class layouts are otherwise unchanged; no public name, signature, layout or ABI
  changed.
- Duplicate resume loops (`resumeWaitersOneByOne` / `resumeSharedWaiters`) remain as reviewed: each
  owner's state type and completion publication differ, and both were checked in reviews 3-5.
- `Composition`'s `WhenMode` / `WhenState` / `WhenChild` names remain per the review-4 decision (they
  name the `whenAll`/`whenAny`-specific composition pieces).
- The `Task`/`Generator` label cleanup touches no member order or access; `Task::Awaiter` stays after
  the task lifecycle methods in the same public block.
- The `WaitTask` refactor preserves the finalizer's shared `WaitEvent` copy and the blocking drive's
  behavior.

## 4. Evidence

```
# Debug suite (rebuilt)
cmake --build build --target test_async -j4
./build/bin/test_async --gtest_brief=1
212 tests from 33 test suites ran; PASSED 212.

# test_asyncqt (Debug)
./build/bin/test_asyncqt --gtest_brief=1
2 tests from 1 test suite ran; PASSED 2.

# ASan + TSan (build-asan / build-tsan)
211/211 pass in each with --gtest_filter=-AsyncQueueTest.AThrowingMoveFailsThePushInsteadOfTerminating
(the same pre-existing Clang 23 coroutine-parameter cleanup report review 3 recorded).

# Header warning check (Clang 23)
-Wall -Wextra -Wshadow -Wpedantic -fsyntax-only include-each: no async/ warnings.
```

## 5. Record updates

- Design: new §2.21, §2.1 field spelling, §2.13/§2.17/§6.5 helper names, §9.2/§10.2 links.
- Memory: structure/naming follow-up bullet.
- README: research index entry.
- No bug record (no defect; naming/structure cleanup only).
