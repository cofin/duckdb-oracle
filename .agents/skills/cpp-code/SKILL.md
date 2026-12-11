---
name: "cpp-code"
description: >-
  Use when authoring, refactoring, or organizing C++17 source and header files
  (src/**, test/**) in duckdb-oracle for class/file layout, linkage hygiene,
  concurrency safety, hot-path performance, and static analysis compliance.
  Don't use for PR review checklists (use review-cpp-code).
---

# C++17 Code Organization & Quality (`cpp-code`)

<!-- truth: start -->
- Scope: `src/**`, `test/**`.
- Order class declarations `public:` (nested types/aliases, constructors/destructor/assignment, public methods) -> `protected:` -> `private:` (private helper methods before data members). Preserve RAII member destruction order (`env_owner` first in `OracleContext`; `conn_handle`/`connection` before `stmt`/`stmthp`).
- In `.cpp` files, include the file's own `.hpp` header first and confine file-private helpers to an anonymous `namespace { ... }`. Merge single-class helpers onto their owning class as private methods, and match header declaration order.
- Guard shared mutable state with `std::mutex` or `std::atomic`, avoid hot-path `getenv()` calls that race with `setenv`/`unsetenv`, eliminate dead code and per-row heap churn, and keep `clang-format` and `clang-tidy` clean.
<!-- truth: end -->

## Header & Source Layout

- **Headers (`src/include/*.hpp`)**:
  - Start with `#pragma once`; keep headers minimal and self-contained without pulling unnecessary transitive includes.
  - Declare only cross-TU public types and functions in headers; keep internal helper functions in `.cpp` anonymous namespaces.
  - Keep `public:` -> `protected:` -> `private:` ordering inside classes, placing private helper methods above private data members unless a member's RAII destruction order requires an explicit comment and position.
- **Sources (`src/*.cpp`, `src/storage/*.cpp`)**:
  - Include own header first, followed by project headers, DuckDB headers, and C++ standard library headers.
  - Place file-local constants and helpers inside `namespace { ... }` (never `static` free functions in headers or leaked names in `namespace duckdb`).
  - Define class constructors, destructor, public methods, and private methods in the same order they appear in the class header.

## Concurrency, Performance & Cleanliness

- Use `std::atomic` or lock-protected access for cross-thread flags (for example `OracleConnectionPool::stale`); never hold pool locks across network I/O or handle destruction.
- Cache process environment flags once (for example `OracleDebugEnabled()`) instead of calling `getenv()` on hot paths while `ScopedTnsAdmin` mutates `TNS_ADMIN`.
- Hoist type dispatch outside per-row fetch/write loops, size buffers from column metadata rather than blanket 4 KB floors, prefer `duckdb_fmt::memory_buffer` over `std::ostringstream`, and avoid $O(N^2)$ scans.
- Remove dead branches, duplicate macros, and unused settings keys rather than working around them.

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && make tidy-check`
- Build and offline unit tests: `make release && make test-unit`
- Live integration suite: `make integration`
