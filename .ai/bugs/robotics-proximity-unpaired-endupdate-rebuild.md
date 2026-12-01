# Bug: an unpaired `CollisionDetector::endUpdate()` still triggers a broadphase rebuild

- **Status**: Fixed (2026-12-01); `ProximityTest.UnpairedEndUpdateDoesNotRebuild` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/proximity`
- **Files**: `CollisionDetector.hpp`

## Symptom and impact

The detector counts `beginUpdate`/`endUpdate` in pairs and `doEndUpdate()` is the "count reached
zero" event (`.ai/design/robotics-proximity-design.md:108,147`). Calling `endUpdate()` when no
update is open leaves the depth at zero and still calls the hook, so every stray call rebuilds the
engine-side broadphase.

## Root cause

```178:185:src/robotics/core/sdk/vine/robotics/proximity/CollisionDetector.hpp
    void endUpdate()
    {
        if (update_depth_ > 0) {
            --update_depth_;
        }
        if (update_depth_ == 0) {
            doEndUpdate();
        }
    }
```

The second condition cannot distinguish "decremented to zero" from "was already zero".

## Suggested fix

Make the hook conditional on a decrement that actually happened, or throw/assert on an unpaired
call and document which contract is chosen. Keep the paired case unchanged:

```cpp
if (update_depth_ == 0) {
    return;               // or throw
}
if (--update_depth_ == 0) {
    doEndUpdate();
}
```

## Fix

`endUpdate()` now returns immediately when the depth is already zero, and calls `doEndUpdate()` only
when its own decrement reaches zero. An unpaired call is ignored rather than thrown: the class is a
base for backend detectors and the other bookkeeping paths (`removeObject`, `clear`,
`updateObjectTransform`) are no-ops for unknown input, so teardown code that closes a batch twice
does not turn a bookkeeping slip into a crash. The `@details` block states both rules.

## Verification

- `ProximityTest.UnpairedEndUpdateDoesNotRebuild`: two real pairs produce exactly two hook calls, an
extra `endUpdate()` adds none, and the next real pair still produces exactly one — the depth did not
drift.
- Mutation check: restoring the old body makes the third and fourth assertions red (the stray call
  and every later stray call rebuild).
