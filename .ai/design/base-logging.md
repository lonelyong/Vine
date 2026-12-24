# vn::logging — levels, destinations and the default logger

> **Status**: living (the per-destination threshold model in 2.1–2.3 is landed; see 9.1)
> **Last verified**: 2026-12-24
> **Scope**: the `src/base/logging` public face: the level vocabulary, destinations (`LogSink`), `Logger`, `LogConfig`, the default logger and the `VN_LOG*` macros. It excludes who installs destinations (appfw, app_shell, product front ends), console routing (`appfw-console.md`) and crash-path diagnostics (`base-crash.md`).
> **Sources**: `src/base/logging/sdk/vine/logging/LogLevel.hpp`, `LogSink.hpp`, `Logger.hpp`, `Log.hpp`, `src/base/logging/src/Log.cpp`, `Logger.cpp`, `LogSink.cpp`, `tests/test_logging/LoggingTest.cpp`
> **Backlog**: none

## 1. Overview

### 1.1 Problem and background

`Logger` currently has one threshold (`Logger::level()` / `setLevel()`) and `LogSink` has none. That threshold gates a record before any destination sees it, so two destinations cannot disagree: a console panel that should show Debug while the rotating file stays at Info cannot be expressed. Raising the logger threshold to Debug for the console also gives the file Debug records; lowering it to Warn for the console also silences the file. Filtering inside one sink callback instead cannot work for the opposite reason: the logger gate has already dropped Debug and Trace before the callback runs.

`Logger::level()` also reports the logger's own gate even when the logger has no destinations (`Logger(name, level, {})`), and `addSink()` leaves a new destination at spdlog's default `Trace`. The value a caller reads and the records a destination accepts are therefore not the same fact.

### 1.2 Goals

- The threshold belongs to the destination (`LogSink`), not to the logger.
- A record reaches a destination exactly when that destination accepts its level; `Off` silences one destination and nothing else.
- A logger's `level()` and `isEnabled()` answer from its destinations (the union), with no second gate that can drift.
- Changing one destination's threshold is safe while other threads log.
- The default product behaviour and cost stay at `Info`: formatting is skipped when no destination accepts the record.

### 1.3 Non-goals

- No per-record filter predicate on a destination: the level is the whole filter domain; a predicate would add an allocation, a closure lifetime and a policy language with one consumer.
- No concurrent `addSink()` / sink removal: destinations are attached before the logger is shared across threads.
- No logger hierarchy, named-logger registry, structured fields or runtime reconfiguration service.
- No console or UI knowledge in this module: the console routing destination belongs to `app_shell` (`appfw-console.md`).
- No change to the format pattern or the source-location parameter of the level methods.

### 1.4 One-paragraph conclusion

**A destination owns its level; a logger applies a default threshold to its destinations and reports the most verbose threshold among them.** `LogSink::level()` / `setLevel()` is an atomic per-destination threshold, the internal spdlog logger gate stays `Trace` so every destination filters itself, and `Logger::isEnabled()` is the union of the destinations' thresholds — so one destination can be more verbose than another without a second gate to keep in sync.

## 2. Design Points

### 2.1 A level belongs to a destination (`G1`, `G4`, `G14`)

- What: `LogSink` carries `level()` and `setLevel(LogLevel)`. Its default is `Trace` (accept everything the logger passes); `Off` accepts nothing. Copies of one `LogSink` share one underlying destination and therefore one threshold.
- Why: "how verbose this destination is" describes the destination. Keeping it on `Logger` forced every destination of that logger to share one answer; the console's own level is a policy of the console destination (`G14`).
- Boundary: logging stores one `LogLevel` per destination and asks no policy question about it. Why a destination chose that level (a configuration key, a command-line flag, a test) is its owner's fact.

### 2.2 A logger's level is its default threshold and the union of its destinations (`G1`, `G4`, `G10`)

- What: the `Logger` constructor's `level` sets every destination's threshold and becomes the default for later `addSink()` calls; `setLevel(level)` sets the default and every destination's threshold; `level()` answers the most verbose threshold among the destinations (`Off` when there are none); `isEnabled(level)` is true when at least one destination accepts `level`. Internally the spdlog logger gate stays `Trace`, so spdlog's per-sink `should_log` is the only gate that can drop a record; `Logger::writeFormatted` early-outs on `isEnabled()`, and `Logger::log()` passes an already-formatted message through so the destinations filter it.
- Why: one source of truth — the destinations — answers both "what may be produced" and "what will any destination accept". A separate spdlog logger gate plus a derived minimum would be two answers that must be recomputed on every threshold change; with the logger gate at `Trace` there is nothing to recompute.
- Boundary: `setLevel()` is a whole-logger operation and resets per-destination overrides to one value. A live per-destination switch uses `LogSink::setLevel()` on the destination handle after it is attached. `addSink()` stays a startup path and is not synchronized with concurrent logging.

### 2.3 A destination threshold is atomic; the logger loop is not (`G10`, `G11`)

- What: `LogSink::level()` and `setLevel()` read and store the underlying spdlog sink's atomic threshold, so one destination can be changed from any thread while other threads log. `Logger::setLevel()` writes each destination's atomic in a loop and is not atomic as a group.
- Why: the console menu changes exactly one destination while worker threads are logging; it must not take the logging path's lock or stop formatting. The existing path already reads each sink's atomic threshold.
- Boundary: a record during a `Logger::setLevel()` call may be accepted by some destinations and not others; a caller that needs a single live switch uses `LogSink::setLevel()` (and the console uses it). `addSink()` is not synchronized with logging.

### 2.4 The default logger and its configuration (`G3`, `G6`)

- What: `LogConfig { level, pattern, sinks }`; `initDefault(config)` rebuilds the default logger, adding a console destination when `sinks` is empty; `defaultLogger()` never throws and falls back to the silent logger after reporting a failure once; `flushDefault()` flushes it; the `VN_LOGT`…`VN_LOGC` macros pass `VN_HERE` and the default logger. `Logger(name, level, sinks, pattern)` sets every supplied destination's threshold to `level`.
- Why: one boot-time place for a product to choose the level, pattern and destinations, with the console fallback guaranteed by `initDefault` rather than hidden in the constructor.
- Boundary: changing a destination after construction is the owner's business; `initDefault()` is a boot/product call, not a runtime tuning API.

### 2.5 The module boundary and failure rule (`G2`, `G7`, `G8`)

- What: no spdlog type appears in the logging public headers; `LogSink` and `Logger` are PImpl value types; every log entry is `noexcept` and a formatting or sink failure is reported once on stderr and dropped.
- Why: the base module stays independent of every caller; a log call never decides control flow; a destination's concrete library is an implementation detail.
- Boundary: no UI, appfw or console vocabulary lives here. Console routing is `app_shell`'s destination (`appfw-console.md` §2.3).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Level vocabulary | `LogLevel` enumerates trace to off; `levelName` / `parseLevel` convert names case-insensitively | landed |
| F2 | Destinations and per-destination threshold | `LogSink` factories plus `level()` / `setLevel(LogLevel)`, with `Off` silences one destination only | landed |
| F3 | Logger threshold | constructor level sets every destination; `setLevel` / `level` / `isEnabled` / `addSink` follow the destinations | landed |
| F4 | Default logger configuration | `LogConfig`, `initDefault`, `defaultLogger`, `flushDefault`, the level macros | landed |

### 3.1.1 F1 Level vocabulary

- **Behaviour**: `LogLevel` orders `Trace`, `Debug`, `Info`, `Warn`, `Error`, `Critical`, `Off`; `levelName()` returns the lowercase spelling; `parseLevel()` accepts any case and maps an unknown name to `Info`.
- **Constraints** (C1): the enumerator order is the severity order; `Off` is the most restrictive value.
- **Requirements** (R1): an unknown or empty name parses as `Info`, never as `Off` or a refusal.
- **Acceptance** (T1): `LogLevelTest.LevelNameIsLowerCase`, `LogLevelTest.ParseLevelIsCaseInsensitive`, `LogLevelTest.ParseLevelUnknownMapsToInfo`.
- **Caveats** (N1): a configuration value written by another build falls back to `Info` rather than refusing to start.

### 3.1.2 F2 Destinations and per-destination threshold

- **Behaviour**: `LogSink` creates `console`, `stream`, `file`, `rotatingFile`, `dailyFile` and `function` destinations; `level()` reports the destination's threshold (`Trace` by default; `Off` for an empty handle), and `setLevel(LogLevel)` sets it. A destination accepts a record when the record's level is at or above its threshold; `Off` accepts none. Copies of one `LogSink` share one destination and one threshold.
- **Constraints** (C2): the threshold is atomic and safe to change while other threads log; an empty handle answers `Off` and ignores `setLevel()`.
- **Requirements** (R2): filtering happens per destination — a destination at `Error` does not receive a `Warn` record while another destination at `Debug` does; `Off` on one destination leaves the others unchanged.
- **Acceptance** (T2, T6): `LogSinkTest.SinkThresholdFiltersOnlyThatSink`, `LogSinkTest.OffSinkIsSilentWhileAnotherLogs`, `LogSinkTest.EmptyHandleAnswersOff`.
- **Caveats** (N2): a `LogSink` shared by two loggers has one threshold for both; give destinations with different policies separate `LogSink` values.

### 3.1.3 F3 Logger threshold

- **Behaviour**: the `Logger(name, level, sinks, pattern)` constructor sets every destination to `level` and records it as the default for `addSink()`; `setLevel(level)` sets the default and every destination; `level()` returns the most verbose destination threshold, or `Off` when there are no destinations; `isEnabled(level)` is true when at least one destination accepts `level`; `addSink(sink)` attaches the destination at the default threshold with the logger's pattern. The spdlog logger gate stays `Trace`; `writeFormatted()` checks `isEnabled()` before formatting and `log()` passes preformatted text through.
- **Constraints** (C3): `Logger::level()` is derived from the destinations, not a stored gate; the logging path is `noexcept` and reports failures once.
- **Requirements** (R3, R4, R5): `Logger::level()` is `Off` with no destinations; construction and `setLevel` apply `level` to every destination; `addSink` applies the default; `isEnabled(level)` is the union of the destinations; formatting is skipped when no destination accepts the record.
- **Acceptance** (T3, T4): `LoggerTest.SetLevelRoundTrips`, `LoggerTest.IsEnabledReflectsLevel`, `LoggerTest.LevelFilteringSuppressesBelowThreshold`, `LoggerTest.LevelIsTheMostVerboseDestinationThreshold`, `LoggerTest.AddedSinkInheritsDefaultLevel`, `LoggerTest.EmptySinkListReportsOff`, `LoggerTest.SetLevelResetsEveryDestination`.
- **Caveats** (N3): `setLevel()` resets every destination to one value and is not atomic across destinations; live per-destination changes use `LogSink::setLevel()`.

### 3.1.4 F4 Default logger configuration

- **Behaviour**: `LogConfig` carries `level` (default `Info`), `pattern` (empty uses the spdlog default) and `sinks`; `initDefault()` rebuilds the default logger and adds a console destination when `sinks` is empty; `defaultLogger()` builds the process logger lazily and answers the silent logger if construction fails; `flushDefault()` forwards to `flush()`; the `VN_LOG*` macros log to the default logger with the call site's `VN_HERE`.
- **Constraints** (C4): `initDefault()` is the only logging entry that may throw; every use path is `noexcept`.
- **Requirements** (R5): a product's configured `level` applies to every destination it passes; an empty sink list still produces a usable logger with a console destination; a sink or formatter failure is reported once and dropped.
- **Acceptance** (T5, T7): `LogTest.SetLevelControlsDefaultLogger`, `LogTest.InitDefaultGuaranteesConsoleSink`, `LoggerTest.SinkThrowingNonStandardExceptionDoesNotPropagate`, `LoggerTest.FormatMismatchDoesNotPropagate`.
- **Caveats** (N4): a file destination keeps its file handle open; a test that removes the file on Windows must drop the logger/sink first (`initDefault()` resets the default logger).

## 4. Public Interface

### 4.1 `LogLevel` (`LogLevel.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `LogLevel` | `Trace / Debug / Info / Warn / Error / Critical / Off` in ascending severity | matches the spdlog levels one-to-one |
| `levelName(LogLevel)` | lowercase name; `"off"` for `Off` | stable configuration vocabulary |
| `parseLevel(std::string_view)` | case-insensitive; unknown or empty maps to `Info` | one parser for every configuration reader |

### 4.2 `LogSink` (`LogSink.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `LogSink::console` / `stream` / `file` / `rotatingFile` / `dailyFile` / `function` | factories for one destination; copies share the destination | unchanged; a shared destination shares its threshold |
| `LogSink::level()` | the destination's minimum accepted level; `Off` for an empty handle | atomic read |
| `LogSink::setLevel(LogLevel)` | sets the destination's threshold; no-op on an empty handle | atomic store, safe while another thread logs |

### 4.3 `Logger` (`Logger.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `Logger()` | silent logger: no destinations, `level()` is `Off` | unchanged |
| `Logger(std::string, LogLevel)` | console destination at `level` | unchanged |
| `Logger(std::string, LogLevel, std::vector<LogSink>, std::string)` | sets every destination's threshold to `level`; an empty list produces no output and reports `Off` | with an empty sink list, `level()` is now `Off` |
| `Logger::name()` / `setPattern` / `flush` | unchanged | — |
| `Logger::level()` | the most verbose destination threshold, or `Off` when none | derived, not a stored gate |
| `Logger::setLevel(LogLevel)` | sets the default and every destination's threshold | resets per-destination overrides |
| `Logger::addSink(LogSink)` | attaches at the logger's default threshold with the logger's pattern | not synchronized with concurrent logging |
| `Logger::isEnabled(LogLevel)` | true iff at least one destination accepts the level | union of the destinations |
| `Logger::log` / `trace` / `debug` / `info` / `warn` / `error` / `critical` | level methods; never throw; failures reported once | location parameter unchanged |

### 4.4 The default logger (`Log.hpp`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `LogConfig` | `{ level = Info, pattern, sinks }` | designated-initializer order is level, pattern, sinks |
| `initDefault(LogConfig)` | rebuilds the default logger; adds a console destination when `sinks` is empty | the one logging entry that may throw |
| `defaultLogger()` | the process logger; never throws | built lazily; silent fallback on failure |
| `flushDefault()` | flushes the default logger | — |
| `VN_LOGT` / `VN_LOGD` / `VN_LOGI` / `VN_LOGW` / `VN_LOGE` / `VN_LOGC` | log at that level with the call site's `VN_HERE` | never throw |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | `LogLevel` is ordered by severity; `Off` accepts no record. |
| C2 | A destination's threshold is atomic; `LogSink::level()` / `setLevel()` are safe while other threads log; an empty handle answers `Off` and ignores `setLevel()`. |
| C3 | No spdlog type appears in a logging public header; a log entry is `noexcept` and failures are reported once on stderr and dropped. |
| C4 | `initDefault()` is the only logging entry that may throw; it guarantees at least one destination by adding a console sink when `sinks` is empty. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | `levelName` returns the lowercase spelling; `parseLevel` is case-insensitive and maps an unknown or empty name to `Info`. |
| R2 | A destination receives a record iff the record's level is at or above that destination's `level()`; `Off` never receives one. |
| R3 | `Logger::level()` is the most verbose destination threshold, or `Off` with no destinations; `Logger::isEnabled(level)` is true iff some destination accepts `level`. |
| R4 | The constructor's `level` sets every destination and becomes the default for `addSink()`; `Logger::setLevel(level)` sets the default and every destination. |
| R5 | Formatting is skipped when `isEnabled(level)` is false; the internal spdlog logger gate does not filter records the destinations accept. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | Copies of one `LogSink` share one destination and one threshold. |
| N2 | `Logger::level()` is derived from the destinations; there is no second stored logger gate that can disagree with them. |
| N3 | `Logger()` is silent with no destinations; `Logger(name, level, {})` produces no output and reports `Off`. |
| N4 | The default logger is usable after `initDefault()` and `defaultLogger()` never throws; `initDefault()` is the only throwing logging entry. |

## 6. Caveats and Traps

### 6.1 A shared destination has one threshold

- How it fails: two loggers share one `LogSink` handle (a file sink or a function sink); one logger's owner calls `setLevel(Debug)` and the other logger's destination silently becomes verbose too.
- How to detect it: a second logger starts receiving records below the level its owner set; `LogSink::level()` reads a value neither owner can explain alone.
- How to prevent it: the level is the destination's property (`G14`). Give a destination with a different policy its own `LogSink`; do not treat a shared handle as per-logger state.

### 6.2 `Logger::setLevel` overwrites per-destination overrides

- How it fails: a caller sets the console destination to `Debug` with `LogSink::setLevel()`, then another path calls `defaultLogger().setLevel(Info)`; the console destination returns to `Info`.
- How to detect it: a configured destination threshold changes after an unrelated `setLevel` call.
- How to prevent it: `Logger::setLevel()` is documented as a whole-logger operation; live per-destination changes use `LogSink::setLevel()` (the console router does).

### 6.3 One record across a non-atomic logger-level change

- How it fails: while `Logger::setLevel()` loops over several destinations, one record can be accepted by a destination already updated and rejected by one not yet updated.
- How to detect it: a single boundary record appears in one destination and not another during a reconfiguration.
- How to prevent it: use `LogSink::setLevel()` for a live single-destination switch; `Logger::setLevel()` is a boot/configuration call. A per-record snapshot is not promised.

### 6.4 File destinations keep their handle open on Windows

- How it fails: `std::filesystem::remove()` fails while a logger still holds a file destination.
- How to detect it: the test removes the file after logging and gets `false`/an access error.
- How to prevent it: scope the logger and sinks, or call `initDefault()` to rebuild the default logger, before removing the file (`tests/test_logging/LoggingTest.cpp` does this).

### 6.5 Every formatted record reads every destination's threshold

- How it fails: with many destinations per logger, `isEnabled()` costs one atomic read per destination on each record; a sink added per feature grows this loop.
- How to detect it: a measured logging hot path grows with the destination count.
- How to prevent it: keep a logger's destination list small (the product uses a handful); a destination is a long-lived output, not a per-record subscriber. If this ever measures hot, a cached union threshold is possible only when all changes go through the logger — the current design deliberately has no such cache (`N2`).

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | Keep one threshold on `Logger` only | A console that asks for `Debug` also gives the file `Debug`; a console that asks for `Warn` also silences the file; `Off` would stop all logging. `G4`, `G5`. | — |
| D2 | Filter inside one sink callback while keeping the logger at `Info` | Debug and Trace records are dropped by the logger gate before the callback; the console menu's lower levels would be dead choices. `G4`. | — |
| D3 | Per-logger per-sink threshold maps or wrapper sinks | A second owner for the destination's policy and more machinery than one atomic on `LogSink`; two loggers sharing a destination would disagree about one destination. `G1`, `G7`, `G14`. | — |
| D4 | A `std::function<bool(LogLevel)>` predicate on `LogSink` | Adds a closure, allocation and an open-ended policy language for a domain whose values are exactly `LogLevel`; `G4`, `G8`, `G10`. | — |
| D5 | Keep the spdlog logger gate and recompute it as the minimum of the sink thresholds | A cached derived gate is a second answer to one question (`G1`) and either a lock or a stale value; spdlog already checks each sink's `should_log`, so setting the logger gate to `Trace` removes the question. | — |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | level names and parsing | `LogLevelTest.LevelNameIsLowerCase`, `LogLevelTest.ParseLevelIsCaseInsensitive`, `LogLevelTest.ParseLevelUnknownMapsToInfo` |
| T2 | one destination's threshold filters only that destination | `LogSinkTest.SinkThresholdFiltersOnlyThatSink` |
| T3 | logger level is derived; `isEnabled` reflects the destinations | `LoggerTest.SetLevelRoundTrips`, `LoggerTest.IsEnabledReflectsLevel`, `LoggerTest.LevelFilteringSuppressesBelowThreshold`, `LoggerTest.LevelIsTheMostVerboseDestinationThreshold` |
| T4 | new destination inherits the default; per-destination override wins; `setLevel` resets; empty list reports `Off` | `LoggerTest.AddedSinkInheritsDefaultLevel`, `LoggerTest.SetLevelResetsEveryDestination`, `LoggerTest.EmptySinkListReportsOff` |
| T5 | default logger level controls output | `LogTest.SetLevelControlsDefaultLogger`, `LogTest.InitDefaultGuaranteesConsoleSink` |
| T6 | an `Off` destination is silent while another still logs; empty handle answers `Off` | `LogSinkTest.OffSinkIsSilentWhileAnotherLogs`, `LogSinkTest.EmptyHandleAnswersOff` |
| T7 | sink and formatting failures never propagate | `LoggerTest.SinkThrowingNonStandardExceptionDoesNotPropagate`, `LoggerTest.FormatMismatchDoesNotPropagate` |

## 9. Status and Evolution

### 9.1 Current Status

Landed: `LogLevel`, `levelName` / `parseLevel`, every `LogSink` factory, `Logger`, `LogConfig`, `initDefault` / `defaultLogger` / `flushDefault` and the `VN_LOG*` macros; the per-destination `LogSink::level()` / `setLevel(LogLevel)` pair and the `Logger` constructor / `addSink` / `setLevel` / `level` / `isEnabled` behaviour in §2.2 are in the tree and covered by `tests/test_logging/LoggingTest.cpp` (`T1`–`T7`).

### 9.2 Known Gaps and Backlog

No open backlog item. Sink removal and adding a destination while another thread logs are deliberately unsupported; a caller that needs a different destination set rebuilds the logger at boot (`initDefault`). A per-record predicate is deliberately not part of the level vocabulary.

### 9.3 Compatibility and Migration

Existing calls keep their outcome when all destinations of a logger share one level: `Logger(name, level, sinks)` and `setLevel(level)` set every destination to `level`, and `level()` / `isEnabled()` return the same answers as before for one or more destinations at that level. Two readings become truthful where they were implicit: `Logger::level()` with no destinations answers `Off` instead of the spdlog default or the constructor value, and `addSink()` now stores the logger's default threshold on the new destination (previously only the logger gate filtered and the sink's own threshold stayed spdlog's `Trace`). No public signature is removed; `Logger` and `LogSink` stay PImpl values, so their object layout and vtables do not change; `LogSink::level()` / `setLevel()` are new non-virtual members.

## 10. References

### 10.1 Code

- `src/base/logging/sdk/vine/logging/LogLevel.hpp`, `LogLevel.cpp`
- `src/base/logging/sdk/vine/logging/LogSink.hpp`, `src/base/logging/src/LogSink.cpp`
- `src/base/logging/sdk/vine/logging/Logger.hpp`, `src/base/logging/src/Logger.cpp`
- `src/base/logging/sdk/vine/logging/Log.hpp`, `src/base/logging/src/Log.cpp`
- `src/base/logging/src/SpdlogInternal.hpp` (the private spdlog mapping — not public)
- `tests/test_logging/LoggingTest.cpp`

### 10.2 Documents and ADRs

- `appfw-console.md` (the console destination that uses a per-destination level)
- `appfw-userio.md` §2.7 (the console panel's collaborators)
- `base-crash.md` (why the crash path does not use logging)

### 10.3 External Sources

- spdlog: `logger::sink_it_` checks each sink's `should_log(msg.level)` before calling the sink; a sink's level is atomic (`sink::set_level` / `sink::level`).
- `/docs` of the logging module are the headers themselves; this page does not restate the header contracts.
