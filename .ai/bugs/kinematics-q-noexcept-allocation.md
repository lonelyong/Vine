# Bug: `Q`'s `noexcept` operations terminate on allocation failure

- **Status**: Fixed (2026-12-02); the static assertions at the end of `QTest.cpp` pin which operations may allocate.
- **Found**: 2026-12-01
- **Module**: `src/robotics/core/kinematics`
- **Files**: `Q.hpp`

## Symptom and impact

`Q` wraps `SmallVector<double, 8>`. Operations marked `noexcept` allocate once the vector grows
past its inline capacity; a failed allocation crosses the exception specification and calls
`std::terminate` instead of propagating `std::bad_alloc` to the caller.

## Root cause

`Q::concat` is `noexcept` and calls `append`; `Q::append(double)` is `noexcept` and calls
`push_back`; `Q::operator*`, `operator*=`, `operator/`, `operator/=` and the sized constructor path
are also `noexcept` while constructing or growing storage:

```117:122:src/robotics/core/sdk/vine/robotics/kinematics/Q.hpp
    Q concat(const Q& right) const noexcept
    {
        Q result(*this);
        result.append(right);
        return result;
    }
```

```130:149:src/robotics/core/sdk/vine/robotics/kinematics/Q.hpp
    Q& append(double value) noexcept
    {
        push_back(value);
        return *this;
    }
    ...
    Q& append(const Q& other) noexcept
    {
        reserve(size() + other.size());
        for (double value : other) {
            push_back(value);
        }
        return *this;
    }
```

## Suggested fix

Remove `noexcept` from every `Q` operation that can allocate or construct a `Q` larger than the
inline capacity. Keep it only on operations that are provably allocation-free, and document the
exception contract.

## Verification plan

- Compile-time assertions that the affected operations are not `noexcept`.
- An allocation-failure injection test with more than eight elements, expecting `std::bad_alloc`
  instead of process termination.
