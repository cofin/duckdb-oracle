---
type: Task
id: "oci-utf8-pooling-and-lifecycle:t02"
chapter_id: oci-utf8-pooling-and-lifecycle
title: "Add RAII statement-cache helpers, cached OracleDebugEnabled, and O(N) HasDuplicateColumnNames"
description: "Introduce OCIStmtReleaseDeleter, OCIStmtPtr, PrepareOCIStatement, thread-safe one-time cached OracleDebugEnabled, and unordered_set-backed HasDuplicateColumnNames in src/include/oracle_utils.hpp."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: characterization
depends_on: ["oci-utf8-pooling-and-lifecycle:t01"]
read_set:
  - "src/include/oracle_utils.hpp:1-144"
  - "src/include/oracle_oci_api.hpp:64-85"
  - "src/include/oracle_oci_api.hpp:171-200"
files:
  - src/include/oracle_utils.hpp
tests: []
estimated_loc: 85
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
created_at: 2026-12-11T01:16:07Z
commit: 015fc9f
tags: [oracle, oci, raii, concurrency, performance]
sources:
  - id: oracle-utils
    resource: repo:src/include/oracle_utils.hpp::HasDuplicateColumnNames
    title: "OCI RAII deleters, statement helpers, and column-name deduplication"
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: "OCIStmtPrepare2, OCIStmtRelease, and OCI_STRLS_CACHE_DELETE declarations"
completed_at: 2026-12-11T04:38:28Z
---

# Add RAII statement-cache helpers, cached OracleDebugEnabled, and O(N) HasDuplicateColumnNames

## Objective & Scope Boundary

Add the reusable RAII statement-cache helpers (`OCIStmtReleaseDeleter`, `OCIStmtPtr`, `PrepareOCIStatement`), the thread-safe one-time cached `OracleDebugEnabled()` helper, and the $O(N)$ `HasDuplicateColumnNames()` implementation in `src/include/oracle_utils.hpp`[^oracle-utils].

Out of scope for this task:
- Do not delete legacy `AllocateOCIStatement` or `AllocateSharedOCIStatement` yet (Chapter 2 migrates all remaining callers and retires them).
- Do not edit call sites in `oracle_connection_manager.cpp`, `oracle_scan.cpp`, `oracle_pushdown.cpp`, `oracle_functions.cpp`, or `oracle_write.cpp` (owned by `t03`, `t04`, and `t05`).

## Bounded Read Manifest

- `src/include/oracle_utils.hpp:1-144` — Complete header (includes, env helpers, `OCIHandleFreeDeleter`, `CheckOCIError`, `AllocateOCIStatement`, `HasDuplicateColumnNames`).
- `src/include/oracle_oci_api.hpp:64-85` — `OCI_DEFAULT`, `OCI_NTV_SYNTAX`, `OCI_STRLS_CACHE_DELETE`.
- `src/include/oracle_oci_api.hpp:171-200` — Dynamically dispatched OCI C API declarations (where `t01` adds `OCIStmtPrepare2` and `OCIStmtRelease`).

## Symbol & Signature Contracts

In `src/include/oracle_utils.hpp`:

1. **Additional includes**:
   - Add `#include "duckdb/common/unordered_set.hpp"` and `#include <limits>`.
2. **`OracleDebugEnabled()`**:
   ```cpp
   inline bool OracleDebugEnabled() noexcept {
       static const bool enabled = []() noexcept {
           const char *val = std::getenv("ORACLE_DEBUG");
           return val != nullptr && val[0] != '\0';
       }();
       return enabled;
   }
   ```
3. **`OCIStmtReleaseDeleter`, `OCIStmtPtr`, and `PrepareOCIStatement`**:
   ```cpp
   struct OCIStmtReleaseDeleter {
       OCIError *errhp = nullptr;
       ub4 release_mode = OCI_DEFAULT;

       void operator()(OCIStmt *stmt) const noexcept {
           if (stmt && errhp) {
               (void)OCIStmtRelease(stmt, errhp, nullptr, 0, release_mode);
           }
       }
   };

   using OCIStmtPtr = std::unique_ptr<OCIStmt, OCIStmtReleaseDeleter>;

   inline OCIStmtPtr PrepareOCIStatement(OCISvcCtx *svchp, OCIError *errhp, const std::string &sql,
                                         const std::string &msg, ub4 release_mode = OCI_DEFAULT) {
       if (sql.size() > static_cast<size_t>(std::numeric_limits<ub4>::max())) {
           throw IOException("%s: SQL statement exceeds maximum OCI length", msg);
       }
       OCIStmt *stmt = nullptr;
       CheckOCIError(OCIStmtPrepare2(svchp, &stmt, errhp, reinterpret_cast<const OraText *>(sql.c_str()),
                                     static_cast<ub4>(sql.size()), nullptr, 0, OCI_NTV_SYNTAX, OCI_DEFAULT),
                     errhp, msg);
       return OCIStmtPtr(stmt, OCIStmtReleaseDeleter {errhp, release_mode});
   }
   ```
4. **$O(N)$ `HasDuplicateColumnNames()`**:
   ```cpp
   inline bool HasDuplicateColumnNames(const vector<string> &names) {
       if (names.size() < 2) {
           return false;
       }
       unordered_set<string> seen;
       seen.reserve(names.size());
       for (const auto &name : names) {
           if (!seen.insert(name).second) {
               return true;
           }
       }
       return false;
   }
   ```
5. **Retained legacy helpers**: Keep `AllocateOCIStatement` and `AllocateSharedOCIStatement` unchanged for Chapter 1 compilation compatibility.

## Edge Cases & Error Semantics

- **Never mix `OCIHandleFree` with `OCIStmtPrepare2`**: `OCIStmtPtr` uses `OCIStmtReleaseDeleter` instead of `OCIHandleFreeDeleter`, preventing handle-free crashes and statement-cache corruption at the type level. All five statement call sites use exclusive `OCIStmtPtr` ownership with zero `std::shared_ptr` control-block overhead.
- **Deleter safety**: `OCIStmtReleaseDeleter::operator()` checks `if (stmt && errhp)` and invokes `OCIStmtRelease` (which returns `OCI_SUCCESS` when `!IsOCILoaded()`), keeping the deleter `noexcept`.
- **Single-instance static across translation units**: Because `OracleDebugEnabled()` is `inline` in a header, C++17 guarantees all translation units share one `static const bool enabled` object initialized at most once under C++11 magic-static synchronization. Treating `ORACLE_DEBUG=""` as disabled (`val[0] != '\0'`) prevents accidental debug spam from empty exports.
- **Small-input fast path in `HasDuplicateColumnNames`**: Queries with `0` or `1` columns return `false` without allocating a hash table.
- **`clang-tidy` compliance**: `static const bool enabled` satisfies `cppcoreguidelines-avoid-non-const-global-variables`, and `OCIStmtPtr` satisfies `modernize-*` and `bugprone-*`.

## Public-Seam Test Blueprint

- **Offline unit suite (`make test-unit`)**: Exercises `HasDuplicateColumnNames` through existing filter pushdown unit tests (`test/unit_tests/test_filter_pushdown.test`) and validates clean compilation and zero `clang-tidy` warnings across every translation unit that includes `oracle_utils.hpp`.
- **Downstream live verification**: `t03` immediately exercises `PrepareOCIStatement(..., OCI_STRLS_CACHE_DELETE)` and `OracleDebugEnabled()` against live Oracle 23ai sessions in `test/integration_tests/test_connection_pool_lifecycle.test`.

## Verification

```bash
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] `src/include/oracle_utils.hpp` defines `OCIStmtReleaseDeleter`, `OCIStmtPtr`, `PrepareOCIStatement`, and `OracleDebugEnabled() noexcept`, and upgrades `HasDuplicateColumnNames()` to $O(N)$ `unordered_set<string>`.
- [ ] Legacy `AllocateOCIStatement` and `AllocateSharedOCIStatement` remain intact so unmigrated Chapter 2 call sites compile cleanly.
- [ ] `make release`, `make lint`, and `make test-unit` pass with exit code `0` and zero `clang-tidy` warnings.

## Notes & Discoveries

- `PrepareOCIStatement` passes `key = nullptr, keylen = 0, mode = OCI_DEFAULT` to `OCIStmtPrepare2`, enabling SQL-text-keyed session caching when `OCI_ATTR_STMTCACHESIZE > 0` and clean uncached prepare/release when `OCI_ATTR_STMTCACHESIZE == 0`.
