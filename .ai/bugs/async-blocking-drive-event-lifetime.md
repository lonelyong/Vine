# Bug: the blocking drive's stack completion event could be destroyed while `release()` ran

- **Module**: `src/base/async`
- **Status**: Fixed
- **Files**: `detail/BlockingDrive.hpp`, `tests/test_async/AsyncTest.cpp`

## Symptom

By reading, `Task::result()` / `runToCompletion()` on a task that completes on another thread (timer thread,
thread pool) could destroy its stack `WaitEvent` and `WaitTask` frame while the completing thread was still inside
`WaitEvent::set()`:

1. The finalizer called `h.promise().event->set()` through a raw pointer to `driveBlocking`'s stack.
2. `std::binary_semaphore::release()` (libstdc++ 16 `semaphore_base.h:146-149`) does `fetch_add(release)` and
   then `__atomic_notify_address(&_M_counter, ...)`; the waiting thread's `acquire()` can return as soon as the
   counter becomes non-zero, before the notify call completes.
3. The waiter returns from `driveBlocking` and ends the stack `WaitEvent` lifetime while the completing thread
   still uses its semaphore address.

## Root cause

`WaitTask::promise_type` held a raw `WaitEvent*`, and `driveBlocking()` kept the event on its own stack. The
completion publication happens inside the semaphore release itself, so waiting for the semaphore does not prove
the releasing call has returned and stopped touching the event.

## Fix

`WaitEvent` is held by `std::shared_ptr<WaitEvent>` in both `driveBlocking()` and the `WaitTask` promise. The
finalizer copies its share before calling `set()`, so the event stays alive through the whole release/notify call
even if the waiter wakes, destroys the driver frame and returns from `driveBlocking` in the meantime. The cost is
one shared allocation per blocking drive; the public API is unchanged.

## Verification

- No sanitizer deterministically reproduced the narrow notify-after-wake window; the finding is a code-path
  argument checked against the standard library implementation and the `[expr.await]` publication rule.
- The existing cross-thread blocking cases (`TaskTest.RunToCompletionPumpsUntilTheTaskFinishesElsewhere`,
  `ThreadPoolSchedulerTest.RunOnPool`, `RunOnPoolVoid`) and `test_async` 211/211 pass.
