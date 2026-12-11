---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t02"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Convert numeric oracle_debug_stats counters to lock-free std::atomic<idx_t>"
description: "Replace the global mutex protecting all 11 numeric counters in oracle_debug_stats with lock-free std::atomic<idx_t> fetch_add and compare_exchange_weak max updates while keeping a narrow mutex only for last_query."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: characterization
depends_on: []
read_set:
  - "src/include/oracle_debug_stats.hpp:1-34"
  - "src/oracle_debug_stats.cpp:1-113"
files:
  - src/include/oracle_debug_stats.hpp
  - src/oracle_debug_stats.cpp
tests: []
estimated_loc: 95
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
created_at: 2026-12-11T01:56:26Z
commit: d90772d
tags: [oracle, performance, concurrency, atomics, debug-stats]
sources:
  - id: debug-stats-hdr
    resource: repo:src/include/oracle_debug_stats.hpp::OracleDebugStatsSnapshot
    title: "Debug instrumentation counters header"
  - id: debug-stats
    resource: repo:src/oracle_debug_stats.cpp::OracleDebugRecordFetch
    title: "Fetch and write debug instrumentation counters"
  - id: streaming-tests
    resource: repo:test/integration_tests/oracle/streaming.test
    title: "Streaming fetch and write array-bound instrumentation assertions"
completed_at: 2026-12-11T16:21:04Z
---

# Convert numeric oracle_debug_stats counters to lock-free std::atomic<idx_t>

## Objective & Scope Boundary

Eliminate global mutex contention on every scan fetch and write execution by converting all 11 numeric counters to lock-free `std::atomic<idx_t>`[^debug-stats-hdr][^debug-stats][^streaming-tests]. Move the file-private `OracleDebugStatsSnapshot` struct into `src/oracle_debug_stats.cpp`'s anonymous namespace so `src/include/oracle_debug_stats.hpp` stays free of internal structs and `<atomic>`, retaining a narrow mutex only for `last_query`.

Out of scope:
- Do not change the SQL-visible counter names or public function signatures (`OracleDebugResetStats`, `OracleDebugRecordFetch`, `OracleDebugRecordScanBufferBytes`, `OracleDebugRecordWriteExecute`, `OracleDebugRecordWriteBufferBytes`, `OracleDebugRecordQuery`, `OracleDebugRecordSettings`, `OracleDebugGetCounter`, `OracleDebugGetLastQuery`).
- Do not modify `src/oracle_functions.cpp`, `src/oracle_scan.cpp`, or `src/storage/oracle_write.cpp`.

## Bounded Read Manifest

- `"src/include/oracle_debug_stats.hpp:1-34"` — `OracleDebugStatsSnapshot` struct and debug stats function declarations.
- `"src/oracle_debug_stats.cpp:1-113"` — current mutex-guarded `MutableStats()` implementation and counter lookup.

## Symbol & Signature Contracts

1. **`src/include/oracle_debug_stats.hpp`**:
   - Remove the internal `struct OracleDebugStatsSnapshot` definition from the public header (its sole user is `src/oracle_debug_stats.cpp`) so `<atomic>` and internal state layout stay private per `cpp-code`.
   - Keep all nine `OracleDebug*` function declarations unchanged.
2. **`src/oracle_debug_stats.cpp`**:
   - Include `"oracle_debug_stats.hpp"` first, then `"oracle_settings.hpp"`, `"duckdb/common/exception.hpp"`, `"duckdb/common/string_util.hpp"`, `<atomic>`, and `<mutex>`.
   - Confine the private snapshot struct and file-private helpers inside `namespace { ... }` per `cpp-code`:
     - Define `struct OracleDebugStatsSnapshot` with all 11 numeric fields as `std::atomic<idx_t>` (`{0}` initializers: `fetch_calls`, `max_rows_per_fetch`, `scan_buffer_bytes`, `write_execute_calls`, `max_write_iters`, `write_buffer_bytes`, `effective_array_size`, `effective_prefetch_rows`, `effective_prefetch_memory`, `effective_connection_limit`, `effective_metadata_result_limit`) plus `string last_query;`.
     - Rename `StatsLock()` to `QueryLock()` (guarding only `last_query` writes, resets, and reads).
     - Keep `OracleDebugStatsSnapshot &MutableStats()`.
     - Add lock-free CAS helper:
       ```cpp
       void UpdateAtomicMax(std::atomic<idx_t> &target, idx_t value) noexcept {
           idx_t current = target.load(std::memory_order_relaxed);
           while (value > current &&
                  !target.compare_exchange_weak(current, value, std::memory_order_relaxed, std::memory_order_relaxed)) {
           }
       }
       ```
   - `OracleDebugResetStats()`: store `0` with `std::memory_order_relaxed` into all 11 atomic counters, then lock `QueryLock()` and call `MutableStats().last_query.clear()`.
   - `OracleDebugRecordFetch(idx_t rows)`: lock-free `stats.fetch_calls.fetch_add(1, std::memory_order_relaxed);` and `UpdateAtomicMax(stats.max_rows_per_fetch, rows);`.
   - `OracleDebugRecordScanBufferBytes(idx_t bytes)`: lock-free `UpdateAtomicMax(stats.scan_buffer_bytes, bytes);`.
   - `OracleDebugRecordWriteExecute(idx_t rows)`: lock-free `stats.write_execute_calls.fetch_add(1, std::memory_order_relaxed);` and `UpdateAtomicMax(stats.max_write_iters, rows);`.
   - `OracleDebugRecordWriteBufferBytes(idx_t bytes)`: lock-free `UpdateAtomicMax(stats.write_buffer_bytes, bytes);`.
   - `OracleDebugRecordSettings(const OracleSettings &settings)`: lock-free `store(..., std::memory_order_relaxed)` for all five `effective_*` atomic counters.
   - `OracleDebugGetCounter(const string &name)`: lock-free `load(std::memory_order_relaxed)` for all 11 counter names (preserving `StringUtil::Lower(name)` and `InvalidInputException("Unknown Oracle debug counter \"%s\"", name.c_str())`).
   - `OracleDebugRecordQuery(const string &query)` and `OracleDebugGetLastQuery()`: guard `MutableStats().last_query` with `lock_guard<std::mutex> guard(QueryLock())`.

## Edge Cases & Error Semantics

- **Concurrent max updates**: `compare_exchange_weak` refreshes `current` on spurious failure or contention and exits immediately once `value <= current`, preventing lost maximums across parallel scan or write threads without locking.
- **Reset safety**: `OracleDebugStatsSnapshot` is non-copyable once it holds `std::atomic<idx_t>`, so `OracleDebugResetStats()` must store `0` into each atomic member individually rather than assigning a fresh struct.
- **Unknown counter lookup**: Preserves exact `InvalidInputException` message for unrecognized counter names.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline debug counter surface | `./build/release/test/unittest "test/unit_tests/test_public_surface.test"` and `make test-unit` | `oracle_debug_reset_stats()`, `oracle_debug_counter(...)`, `oracle_debug_last_query()`, and unknown counter error pass without Instant Client |
| Streaming bounds instrumentation | `test/integration_tests/oracle/streaming.test` (at chapter checkpoint) | All 11 counter assertions match expected values |

## Verification

```bash
clang-format --dry-run --Werror src/include/oracle_debug_stats.hpp src/oracle_debug_stats.cpp
make release
make lint
./build/release/test/unittest "test/unit_tests/test_public_surface.test"
make test-unit
```

## Acceptance Criteria

- [ ] Maps to R3: `OracleDebugStatsSnapshot` is confined to `src/oracle_debug_stats.cpp`'s anonymous namespace (no `<atomic>` or internal struct in `src/include/oracle_debug_stats.hpp`) and all 11 numeric fields are `std::atomic<idx_t>`.
- [ ] `OracleDebugRecordFetch`, `OracleDebugRecordScanBufferBytes`, `OracleDebugRecordWriteExecute`, `OracleDebugRecordWriteBufferBytes`, `OracleDebugRecordSettings`, and `OracleDebugGetCounter` acquire zero mutexes and use `fetch_add` / `compare_exchange_weak` / `store` / `load`.
- [ ] Only `last_query` updates, resets, and reads lock `QueryLock()`.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- `OracleDebugStatsSnapshot` is referenced solely inside `oracle_debug_stats.hpp` and `oracle_debug_stats.cpp`, so making its numeric members `std::atomic<idx_t>` requires zero edits to any caller TU.
- Sandbox verification notes: `make release` ran with `CCACHE_DISABLE=1` (read-only `~/.cache/ccache`), `make lint`'s `format-check` could not pip-install `black==24.*` offline so formatting and static analysis were verified directly via `clang-format --dry-run --Werror src/include/oracle_debug_stats.hpp src/oracle_debug_stats.cpp` and `clang-tidy` on `src/oracle_debug_stats.cpp` (whole-tree `make tidy-check` saw a concurrent edit in `src/storage/oracle_catalog.cpp`), and `test/integration_tests/oracle/streaming.test` remains deferred to the live Oracle chapter checkpoint.
