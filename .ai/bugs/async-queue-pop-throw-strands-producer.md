# Bug: a throwing pop move freed the slot without reaching the producer hand-off

- **Module**: `src/base/async`
- **Status**: Fixed
- **Files**: `AsyncQueue.hpp`, `tests/test_async/AsyncTest.cpp`

## Symptom

On a bounded `AsyncQueue` with a producer parked on a full queue, `pop()` removed the front element and then a
throwing move of the element out of `await_resume()` failed the pop task. The slot had already been freed, but
the pop never reached its `WakePeerAwaiter` hand-off, so the parked producer stayed suspended forever on a free
slot. A standalone probe sweeping the throwing move across the pop path reproduced it deterministically at the
second move (pop threw, the producer was not woken after 200 ms, and only `close()` released it).

## Root cause

`QueuePopAwaiter::await_resume()` built a local `std::optional<T> value`, called `state_->items.pop_front()` and
`peer_waiting_ = !state_->pushers.empty()`, and then returned `value` by value. When the compiler moved that
returned optional (the destructor's output showed a move after `pop_front()`), a throwing `T` move escaped the
`co_await` in `popWithState()` before `if (awaiter.hasWaitingPeer()) co_await WakePeerAwaiter{...}` ran. The moved
slot was real; the hand-off was lost with the error.

## Fix

`QueuePopAwaiter::await_resume()` now constructs the return object in place
(`std::optional<T>{ std::in_place, std::move(state_->items.front()) }`) while holding the queue lock and removes
the element in a `CommitPop` guard's destructor only when `std::uncaught_exceptions() == 0`. A throwing move
therefore leaves the element and its slot in the queue, and a successful return reaches `popWithState()` with no
further move before the hand-off; only later moves (`co_return` into the `Task<T>`) can throw, after the peer was
already handed the slot.

## Verification

- Added `AsyncQueueTest.APopWhoseMoveThrowsStillHandsItsFreedSlotToAProducer`: sweeps the throwing move across the
  pop path with a parked producer, checks that whenever the original element left the queue the producer finished,
  and closes/joins to clean up. Before the fix the probe failed at move 2 with the producer still parked.
- `test_async` 211/211 passes; the new test passes under ASan and TSan.
