# Bug: a top-level `<obj parent_frame="...">` is silently ignored

- **Status**: Fixed (2026-12-02); `WorkcellIOTest.TopLevelParentFrameIsResolved` and `WorkcellIOTest.UnknownParentFrameThrows` cover it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/io`
- **Files**: `WorkcellIO.cpp`

## Symptom and impact

A root-level object with an explicit `parent_frame` loses that attribute: the object is attached to
the world frame instead. No warning is recorded and no error is thrown, so a round trip silently
changes the scene graph. The IO contract says a load failure throws and a non-fatal problem goes
into `msgs` (`.ai/design/robotics-io-design.md:228`), neither of which happens here.

## Root cause

```260:277:src/robotics/io/src/WorkcellIO.cpp
    // Resolve the parent frame: explicit parent_frame attribute or the parent's base frame.
    raw_ptr<kinematics::Frame> parent_frame      = parent ? parent->baseFrame() : nullptr;
    const String               parent_frame_name = attr(xe, "parent_frame");
    if (!parent_frame_name.empty() && parent) {
        ...
    }

    if (ctx.cell->addObject(std::move(object), parent_frame) == nullptr) {
```

The `&& parent` guard makes the attribute unreachable for a top-level object; the resolved frame
name is never reported.

## Suggested fix

Either resolve a root-level `parent_frame` against already-added objects (and the world frame) by
name, or reject the file with `std::runtime_error` when the attribute cannot be resolved. If a
resolution is deferred for nesting reasons, append a warning to `ctx.msgs` instead of dropping it
silently.

## Verification plan

- A top-level `<obj parent_frame="frame_of_another_object">` loads mounted on that frame, or throws
  with a message naming the unresolved frame.
- A valid nested `parent_frame` case continues to load unchanged.
