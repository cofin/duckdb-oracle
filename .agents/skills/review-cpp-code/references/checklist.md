# C++17 Code Review Checklist (`CPP-01`..`CPP-06`)

Scope: `src/**`, `test/**`.

| Rule ID | Severity | Check |
| :--- | :--- | :--- |
| `CPP-01` | `P2` | **Header & Class Declaration Ordering**: Headers start with `#pragma once`, avoid unnecessary transitive includes, and order classes `public:` (nested types/aliases -> constructors/destructor/assignment -> public methods) -> `protected:` -> `private:` (private helper methods before data members, while strictly preserving RAII member destruction order). |
| `CPP-02` | `P2` | **Translation-Unit Organization & Linkage**: Each `.cpp` includes its own header first, confines file-private helpers and constants to an anonymous `namespace { ... }` (never leaking internal helpers into headers or outer `namespace duckdb`), merges single-class helpers onto their owning class as private methods, and orders `.cpp` member definitions to match header declaration order. |
| `CPP-03` | `P0` | **Concurrency, Atomics & Process-Global State**: Shared mutable state uses `std::mutex` or `std::atomic` consistently across all readers/writers (`pool->stale`), hot paths never call `getenv()` concurrently with `setenv`/`unsetenv` (`ScopedTnsAdmin`), and locks are never held across blocking OCI calls or handle teardown. |
| `CPP-04` | `P1` | **Buffer Sizing, Allocation & Hot-Path Efficiency**: Vectorized scan/write loops hoist column type dispatch outside the per-row loop, avoid per-row `std::string`/`Value`/`std::ostringstream` heap churn, size buffers proportionally to column metadata rather than blanket 4 KB floors, and avoid $O(N^2)$ helper scans or unpruned weak-pointer registries. |
| `CPP-05` | `P2` | **Dead Code, Redundant Wrappers & Static Analysis**: No unreachable checks, duplicate macros/constants, unused settings keys, redundant pass-through wrappers, or `clang-format` / `clang-tidy` violations. |
| `CPP-06` | `P1` | **Strong vs. Weak Test Verification**: New tests exercise real public seams (`ATTACH`, `oracle_scan`, `oracle_query`, `oracle_execute`, `CREATE SECRET`), assert exact data fidelity (diacritics, trailing `0x00` bytes, negative error boundaries) instead of lossy casts or tautologies, and isolate environment variables (`NLS_LANG`, `TZ`, `OCI_LIB_DIR`). |
