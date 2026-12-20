# Bug: `appendWarning` writes past the end of its formatted string

- **Status**: Fixed (2026-12-02); `IoUtilsTest.AppendWarningWritesTheExactText` covers it (the long payload makes the overflow visible to ASan).
- **Found**: 2026-12-01
- **Module**: `src/robotics/io`
- **Files**: `IoUtils.hpp`

## Symptom and impact

Every warning emitted through `appendWarning` can write one byte outside the buffer. Warning
paths are ordinary IO events (unsupported material type, unknown geometry, unresolved references),
so this is reachable without a malformed adversary input. The result is undefined behaviour,
typically heap corruption or an ASan report.

## Root cause

`vsnprintf(nullptr, 0, ...)` returns the number of characters **without** the terminating NUL.
The buffer is sized to that count, but the second call is told it has room for one more byte:

```155:157:src/robotics/io/src/IoUtils.hpp
    if (length > 0) {
        std::string buffer(static_cast<std::size_t>(length), '\0');
        std::vsnprintf(buffer.data(), static_cast<std::size_t>(length) + 1, fmt, args);
```

`vsnprintf` therefore writes its terminator at `buffer.data()[length]`, past `size()`.

## Suggested fix

Allocate `length + 1` bytes and pass the same capacity:

```cpp
std::string buffer(static_cast<std::size_t>(length) + 1, '\0');
std::vsnprintf(buffer.data(), buffer.size(), fmt, args);
buffer.resize(static_cast<std::size_t>(length));
```

## Verification plan

- A unit test that calls `appendWarning` with a `%s` payload and checks the exact resulting text.
- The same test under ASan, asserting no heap-buffer-overflow report.
