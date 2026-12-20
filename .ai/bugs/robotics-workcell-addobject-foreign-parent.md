# Bug: `Workcell::addObject` accepts a parent frame from another workcell

- **Status**: Fixed (2026-12-01); `WorkcellTest.ForeignParentFrameIsRejected` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/workcell`
- **Files**: `Workcell.cpp`, `Workcell.hpp`

## Symptom and impact

An object mounted on a frame that is neither the workcell's world frame nor a frame owned by one
of its objects is nevertheless accepted. It is registered in `objects_` and its base frame is
attached to a foreign tree, so `parentObject()` / `findObject(frame)` and `allFrames()` cannot
see the relationship. If the foreign owner is destroyed, the mounted frame keeps a dangling
`parent()` pointer. `changeObjectParent` already enforces the rule, so the two entry points
disagree.

## Root cause

`addObject` checks only null, duplicate names and cycles:

```36:45:src/robotics/core/src/workcell/Workcell.cpp
    const auto attach = parent_frame ? parent_frame : world_frame_.get();
    ...
    object->workcell_ = this;
    attach->addChild(object->baseFrame());
```

`changeObjectParent` performs the missing ownership check:

```179:182:src/robotics/core/src/workcell/Workcell.cpp
    // 新父坐标系必须属于本工作站(或为 world)
    if (new_parent_frame != world_frame_.get() && !findObject(new_parent_frame)) {
        return false;
    }
```

## Suggested fix

Apply the same predicate in `addObject` before mutating anything, and share one helper so the
two paths cannot diverge again. The documented frame-ownership invariant is in
`Device.hpp:156-163`.

## Fix

`Workcell::isMountableOn(object, frame)` is the one predicate both entry points decide through: a
mount parent must be the world frame or a frame owned by one of this workcell's objects, and
mounting must not create a cycle. `addObject` now runs it before setting `workcell_`, attaching
the base frame or inserting into `objects_`; `changeObjectParent` runs it in place of its inline
ownership and cycle checks (the unchanged-parent early return stays). An object rejected here is
still consumed by the by-value `unique_ptr` parameter, which is the method's existing failure
contract for every other rejection.

## Verification

- `WorkcellTest.ForeignParentFrameIsRejected`: mounting on a second workcell's frame returns
  `nullptr`, leaves this workcell empty, leaves the foreign base frame childless and its frame tree
  at world + base, and still accepts a workcell-owned frame afterwards; `changeObjectParent` with
  the same foreign frame is rejected as before.
- Mutation check: restoring the cycle-only check makes the case red (`addObject` returns a
  pointer, the object is registered, the foreign frame gains a child and its tree grows to 3).

## Design constraints

- `G1`: "which workcell owns this frame" has one answer, used by both mount entry points.
- `G4`: a rejected parent fails before any state is changed, and the failure mode is documented on
  `addObject`.
