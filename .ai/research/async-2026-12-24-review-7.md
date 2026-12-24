# async review 7: public names align with their concepts and mainstream vocabulary

> **Status**: draft, non-authoritative - a working record. The changes below landed in the same
> batch; the normative text is `.ai/design/async-design.md` §2.22.
> **Last verified**: 2026-12-24, tree `fef27feb` plus the review-5, review-6 and review-7 batches.
> **Scope**: `src/base/async/sdk/vine/async/**` public names and comments, `tests/test_async`, and
> call sites outside the module, against C++20/23, P2300/P3149, cppcoro, folly::coro, Tokio and .NET.
> **Sources**: `Cancellation.hpp`, `When.hpp`, `Task.hpp`, `AsyncLatch.hpp`, `AsyncReaderWriterLock.hpp`,
> `Scheduler.hpp`, `ThreadPoolScheduler.hpp`, `WithTimeout.hpp`, `StopToken.hpp`, `detail/Composition.hpp`,
> `tests/test_async/AsyncTest.cpp`, `src/apps/vntest/plugins/demo_plugin/src/DemoScene.cpp`.

## 1. Why this round

Reviews 3-6 fixed lifetime, value-boundary, exception-specification and internal naming defects.
This pass evaluates the public vocabulary against mainstream concepts and aligns the names that
still describe a different subject than the code. `Task::result()` is explicitly kept: its blocking,
consuming .NET-style read is documented and D4 already chose that name. Every other accepted item
is source-level alignment with no behavior or layout change.

## 2. Findings and changes

### R1 (concept/naming): `CancelPolicy` named a composition's child disposition

- **Where**: `Cancellation.hpp`'s `enum class CancelPolicy`.
- **Why**: the enum decides what a composition does with the children it is no longer waiting for.
  `Destroy` is used by `whenAny`/`withTimeout` on a normal winner and by a failure teardown, not only
  by cancellation; `Scope::join` already has its own `JoinPolicy` because a scope's children are
  self-owned. The old name stated a narrower, different concept.
- **Fix**: `CompositionPolicy` (values `Destroy` / `StopAndWait` unchanged), pairing with
  `CompositionOptions::policy`; all call sites, docs and tests follow.

### R2 (naming): `AnyTask` suggested type erasure but was `Task<void>`

- **Where**: `Task.hpp`'s `using AnyTask = Task<void>;` and every `std::vector<AnyTask>` overload.
- **Why**: the alias names neither a result nor a void task; it reads like `std::any` or a type-erased
  task container, while `Task<void>` is the standard C++/cppcoro/folly spelling for a result-less
  task. The only conversion is `discard(Task<T>) -> Task<void>`.
- **Fix**: remove the alias; container overloads spell `std::vector<Task<void>>`. The detail helper
  `toAnyTasks` becomes `toVoidTasks`; `discard()` is unchanged. `AsyncHeaderLinkTest` and appfw's
  demo plugin call sites are updated.

### R3 (naming): `AsyncLatch::isReady()` broke the `std::latch` mirror

- **Where**: `AsyncLatch.hpp`; `count_down()` and `wait()` already mirror `std::latch`, but the
  query did not.
- **Fix**: `try_wait()` with the same "count has reached zero" answer; comments and the `test_async`
  cases follow.

### R4 (naming): `AsyncReaderWriterLock` private predicates used Reader/Writer

- **Where**: the private `tryAcquireReader()` / `tryAcquireWriter()` and locked forms used the
  reader/writer nouns while the public operations are `readLock()` / `writeLock()` /
  `unlockRead()` / `unlockWrite()`.
- **Fix**: `tryAcquireRead()` / `tryAcquireWrite()` and `tryAcquireReadLocked()` /
  `tryAcquireWriteLocked()`. Public operations and guards are unchanged.

### R5 (doc alignment, no rename): scheduling and cancellation vocabulary

- `resumeOn()` is the single-coroutine hop (`co_await s.schedule()`, P2300's `schedule`/`transfer`
  act), unlike cppcoro's `resume_on(scheduler, awaitable)`; `scheduleOn(scheduler, task)` is the
  start-on shape (P2300's `on`). The doc comments now state that mapping; no public rename.
- Token-level operations keep the standard `stop` words (`currentStopToken()`,
  `withEnvironmentToken()`, `requestStop()`, `StopAndWait`); async touch points keep the core
  alias's `Cancel` words (`CancellationToken`, `TaskCancelledException`, `withCancellation()`,
  `throwIfCancelled()`). This is a two-layer vocabulary, not two mechanisms.
- `run()` / `runOn()` remain the C# `Task.Run` equivalent (now stated as a raw-pool sibling of
  `scheduleOn()`); `AsyncLockGuard`'s `unique_lock`-shaped surface is already documented.

## 3. Assessed and kept

- `Task::result()`: kept by explicit decision; the blocking/consuming `.NET .Result`-style name is
  documented, and D4 rejected a duplicate `syncWait()`.
- `AsyncConditionVariable`'s sticky notification, `AsyncQueue`'s `capacity == 0` unbounded convention,
  `Scope`'s non-waiting destructor / `JoinPolicy::Abandon` default, and `TaskCompletionSource`'s
  lack of `setCanceled()` are documented semantic choices, not naming drift.
- `Task` / `SharedTask` / `DetachedTask` / `Generator` / `Scope`, `TaskCompletionSource`,
  `AsyncQueue`, `whenAll` / `whenAny` / `withTimeout` / `retry` / `transform` / `andThen`,
  `Scheduler`, std-mirroring snake_case methods (D6), and `ScopeExit` / `makeScopeExit` stay.
- `ScopeExit::dismiss()` matches folly's `ScopeGuard`; `AsyncLockGuard`'s name is retained.
- No public ABI/layout or runtime behavior changed; removed/renamed names are source-level changes
  listed in design §9.3.

## 4. Evidence

```
# Debug suite (rebuilt)
cmake --build build --target test_async -j4
./build/bin/test_async --gtest_brief=1
212 tests from 33 test suites ran; PASSED 212.

# test_asyncqt (Debug)
./build/bin/test_asyncqt --gtest_brief=1
2 tests from 1 test suite ran; PASSED 2.

# appfw demo plugin (DemoScene.cpp call site)
cmake --build build --target vn_plugin_demo_plugin -j4
built.

# ASan + TSan (build-asan / build-tsan)
211/211 pass in each with --gtest_filter=-AsyncQueueTest.AThrowingMoveFailsThePushInsteadOfTerminating
(the same pre-existing Clang 23 coroutine-parameter cleanup report review 3 recorded).

# Header warning check (Clang 23)
-Wall -Wextra -Wshadow -Wpedantic -fsyntax-only include-each: no async/ warnings.
```

## 5. Record updates

- Design: new §2.22, current name references, §9.2/§9.3 migration and §10.2 link.
- Memory: naming alignment bullet and current contracts (`try_wait`, `CompositionPolicy`,
  `Task<void>`).
- README: research index entry.
- No bug record (naming alignment only, no defect).
