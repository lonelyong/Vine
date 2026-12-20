# Bug: `CollisionResult::hasCollision` reports a collision for an empty contact list

- **Status**: Fixed (2026-12-01); `CollisionResultTest.EmptyPairIsNotACollision` covers it.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/proximity`
- **Files**: `CollisionResult.hpp`

## Symptom and impact

The method documents "true when at least one pair has contacts", but it returns true whenever the
`pairs` map is non-empty. A backend that inserts a pair key and then discovers no contacts leaves
an empty vector; `hasCollision()` then says the scene is colliding while `hasSameCollisionPairsAs`
explicitly treats such a pair as non-colliding. Callers that branch on `hasCollision()` take the
wrong path.

## Root cause

```29:37:src/robotics/core/sdk/vine/robotics/proximity/CollisionResult.hpp
    /**
     * @brief Returns whether any collision was detected.
     *
     * @return true when at least one pair has contacts.
     */
    bool hasCollision() const
    {
        return !pairs.empty();
    }
```

Compare the same file's `:52-55`, where an empty contact vector is already the deciding factor.

## Suggested fix

Use `std::any_of(pairs.begin(), pairs.end(), [](const auto& entry) { return !entry.second.empty(); });`
and state in the same header whether an empty pair entry is allowed to remain in the result at all.

## Fix

An empty contact vector records "this pair was checked and did not collide", and `CollisionResult`
now answers "does this pair collide" once: `static bool pairCollides(contacts)` (contacts
non-empty). `hasCollision()` checks any pair through it, and `hasSameCollisionPairsAs()` counts and
compares only colliding pairs — so a pair with no contacts no longer differs from a pair the result
never mentioned, while contact counts and positions stay ignored. The `pairs` field and both
queries state the contract in the header.

## Verification

- `CollisionResultTest.EmptyPairIsNotACollision`: one empty pair is not a collision and matches an
  empty result; an empty pair does not hide a colliding one; empty vs filled contacts for the same
  pair differ in both directions.
- Mutation check: restoring `return !pairs.empty();` turns the first assertion red.

## Design constraints

- `G1`: one definition of "this owner pair collides", shared by `hasCollision()` and
  `hasSameCollisionPairsAs()`.
- `G4`: the empty-vector entry is documented as a checked, non-colliding pair instead of being an
  unwritten convention.
