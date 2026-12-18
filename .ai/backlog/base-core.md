# base/core backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

## 1. Actionable Now (No Trigger)

Empty.

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T1 | Thread-safe weak reference (`WeakRefCounted` / `weak_intrusive_ptr`) | Implement the monitor header, the mint-and-lock handle, the allocation contract and the acceptance cases and measurements of `base-weak-reference.md` in a new `base/core` header (planned; not in the tree). | The first type that needs a thread-safe `lock()` upgrade from a weak handle | `../design/base-weak-reference.md` §2, §8; `../decisions/ADR-2026-12-18-a-weak-reference-is-a-monitor-header-before-the-object.md` |
