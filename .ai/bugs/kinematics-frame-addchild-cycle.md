# Bug: `Frame::addChild` can create a cycle and hang tree traversal

- **Status**: Fixed (2026-12-02); `FrameTest.AddChildRejectsAnAncestor` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `Frame.cpp`, `Frame.hpp`

## Symptom and impact

`Frame::addChild` rejects a null child, self and a child that already has a parent, but accepts an
ancestor of `this` as a child. That creates a parent cycle; `rootOf`, `frameInWorld`,
`frameInFrame` and `QState::setup` then loop forever.

## Root cause

```45:58:src/robotics/core/src/kinematics/Frame.cpp
void Frame::addChild(raw_ptr<Frame> child)
{
    if (!child) {
        throw std::invalid_argument("Frame::addChild, child is null");
    }
    if (child == this) {
        throw std::invalid_argument("Frame::addChild, cannot add self as child");
    }
    if (child->parent_) {
        throw std::invalid_argument("Frame::addChild, child already has a parent");
    }
    child->parent_ = this;
    children_.push_back(child);
}
```

The "self" check is only the degenerate case of "child is an ancestor". `rootOf` walks parents
until null:

```14:21:src/robotics/core/src/kinematics/Frame.cpp
raw_ptr<const Frame> rootOf(raw_ptr<const Frame> frame)
{
    raw_ptr<const Frame> root = frame;
    while (root->parent()) {
        root = root->parent();
    }
    return root;
}
```

## Suggested fix

Before attaching, walk from `this` up through its parents and throw `std::invalid_argument` if
`child` is found. State the acyclicity requirement in `Frame::addChild`'s documentation.

## Verification plan

- Build a chain `root -> a -> b`; `b.addChild(root)` throws and leaves all parent/child links
  unchanged.
- `Frame::frameInFrame(a, b, state)` still terminates after the rejected call.
