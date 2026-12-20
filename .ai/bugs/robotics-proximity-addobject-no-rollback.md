# Bug: `CollisionDetector::addObject` is not atomic when a backend hook or insertion throws

- **Status**: Fixed (2026-12-01); `ProximityTest.AddObjectRollsBackWhenAHookThrows` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/proximity`
- **Files**: `CollisionDetector.hpp`

## Symptom and impact

`addObject` calls `doAddCollisionObject` for each accepted body as it goes and only records the
owner in `object_objects_map_` at the end. If a later hook returns/throws, or the map insertion
allocates and throws, bodies already registered in the backend have no entry in the bookkeeping.
`removeObject` and `clear` can then never remove them, and a later `addObject` for the same owner
can register duplicates.

## Root cause

```111:120:src/robotics/core/sdk/vine/robotics/proximity/CollisionDetector.hpp
    std::vector<vn::intrusive_ptr<CollisionObject>> accepted;
    accepted.reserve(objects.size());
    for (const auto& cobj : objects) {
        if (cobj != nullptr && doAddCollisionObject(cobj.get())) {
            accepted.push_back(cobj);
        }
    }
    if (!accepted.empty()) {
        object_objects_map_[object] = std::move(accepted);
    }
```

The backend mutation happens during collection; the owning record is committed afterwards.

## Suggested fix

Stage all decisions first, then either make the backend registration transactional or roll back
already-added bodies with `doRemoveCollisionObject` in a `catch` block before rethrowing. State
the failure contract in the header: either the owner is fully registered or no body is.

## Fix

`addObject` now registers all-or-nothing. The owning map entry is created first (an allocation
failure there happens before any engine-side change); the body list is reserved next (likewise);
then each accepted body is appended as the hook returns true. On any throw the bodies accepted so
far are removed through `doRemoveCollisionObject`, the entry is erased and the exception is
rethrown. An owner with no accepted body leaves no entry. The header states the contract, including
the new hook rule that a throwing `doAddCollisionObject` must not leave the body registered.

## Verification

- `ProximityTest.AddObjectRollsBackWhenAHookThrows`: a mock whose second `doAddCollisionObject`
  throws leaves no body in the engine side and no owner record (a following `removeObject` is a
  no-op); a retry registers exactly the two bodies in order, and `clear` empties both sides.
- Mutation check: restoring the old body leaves the first body registered and the retry duplicates
  it (3 bodies), so the case goes red.
- The bookkeeping-allocation paths need no injected failure test: the map entry and the reservations
  are taken before the first hook call, so an allocation failure cannot leave a registered body.

## Design constraints

- `G10`: the registration path costs its failure mode — the base class, not each backend, restores
  the invariant "registered body ⇔ owner record".
- `G4`: the header states the strong guarantee and the hook's obligation.
