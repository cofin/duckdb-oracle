---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t05"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Skip read-only OCITransRollback RTT via transaction_dirty and zero-RTT OCI_ATTR_TRANSACTION_IN_PROGRESS"
description: "Track transaction_dirty on OracleConnectionHandle and query local zero-RTT OCI_ATTR_TRANSACTION_IN_PROGRESS (ub4 on OCI_HTYPE_SESSION) in ~OracleConnectionHandle so clean read-only releases skip OCITransRollback."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "zero-rtt-pool-catalog-and-binary-scans:t01"
read_set:
  - "src/include/oracle_connection_manager.hpp:55-76"
  - "src/oracle_connection_manager.cpp:135-162"
files:
  - src/include/oracle_connection_manager.hpp
  - src/oracle_connection_manager.cpp
tests: []
estimated_loc: 70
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
tags: [oracle, oci, pooling, zero-rtt, lifecycle]
sources:
  - id: conn-mgr-hdr
    resource: repo:src/include/oracle_connection_manager.hpp::OracleConnectionHandle
    title: "Connection pool handle, context, and lifecycle definitions"
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire
    title: "Connection pool checkout and release implementation"
  - id: sibling-spec
    resource: repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md
    title: "Prerequisite specification establishing atomic pool->stale, last_used, 30s idle OCIPing, and checkout sync"
completed_at: 2026-12-11T16:25:50Z
---

# Skip read-only OCITransRollback RTT via transaction_dirty and zero-RTT OCI_ATTR_TRANSACTION_IN_PROGRESS

## Objective & Scope Boundary

Eliminate the unconditional `OCITransRollback` network round-trip on every read-only connection release by adding `transaction_dirty` tracking to `OracleConnectionHandle` and checking local zero-RTT `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`, 4-byte `ub4` on `OCI_HTYPE_SESSION`) inside `~OracleConnectionHandle()`[^conn-mgr-hdr][^conn-mgr].

Out of scope:
- Do not re-plan or alter `OCIEnvNlsCreate(873, 873)`, `NLS_SORT = 'BINARY'`, `OCISessionBegin(..., OCI_STMT_CACHE)`, atomic `pool->stale`, `last_used`, 30-second idle `OCIPing`, or checkout `OCI_ATTR_CALL_TIMEOUT` / `OCI_ATTR_STMTCACHESIZE` sync landed by `encoding-reliability-and-cleanup`[^sibling-spec].
- Do not modify `src/storage/oracle_write.cpp` or `src/oracle_functions.cpp` (owned by `t08`).

## Bounded Read Manifest

- `"src/include/oracle_connection_manager.hpp:55-76"` — `OracleConnectionHandle` struct definition and private members.
- `"src/oracle_connection_manager.cpp:135-162"` — `OracleConnectionHandle` constructor and destructor.

## Symbol & Signature Contracts

1. **`src/include/oracle_connection_manager.hpp`**:
   - Keep `public:` -> `private:` layout on `OracleConnectionHandle` per `cpp-code`, adding:
     ```cpp
     void MarkTransactionDirty() noexcept {
         transaction_dirty = true;
     }

     void ClearTransactionDirty() noexcept {
         transaction_dirty = false;
     }
     ```
   - Add private member `bool transaction_dirty = false;` after `bool unusable = false;`.
2. **`src/oracle_connection_manager.cpp`**:
   - Add a file-private helper inside `namespace { ... }` per `cpp-code`:
     ```cpp
     bool HasSessionTransactionInProgress(OracleContext &ctx) noexcept {
         if (!ctx.authp || !ctx.errhp) {
             return true;
         }
         ub4 tx_in_progress = 1;
         ub4 val_len = sizeof(tx_in_progress);
         auto status = OCIAttrGet(ctx.authp, OCI_HTYPE_SESSION, &tx_in_progress, &val_len,
                                  OCI_ATTR_TRANSACTION_IN_PROGRESS, ctx.errhp);
         return status != OCI_SUCCESS || tx_in_progress != 0;
     }
     ```
   - In `OracleConnectionHandle::~OracleConnectionHandle()`:
     - Preserve the atomic `pool->stale.load(std::memory_order_acquire)` check and `ctx->last_used = std::chrono::steady_clock::now();` update from `encoding-reliability-and-cleanup`.
     - Replace the unconditional `(void)OCITransRollback(ctx->svchp, ctx->errhp, OCI_DEFAULT);` inside `if (!unusable && !pool->stale.load(std::memory_order_acquire) && ctx->svchp && ctx->errhp)` with:
       ```cpp
       if (transaction_dirty || HasSessionTransactionInProgress(*ctx)) {
           (void)OCITransRollback(ctx->svchp, ctx->errhp, OCI_DEFAULT);
       }
       transaction_dirty = false;
       if (!IsOracleContextHealthy(*ctx, false)) {
           unusable = true;
       }
       ```
     - Keep `pool->lock` strictly around pool bookkeeping (never held across `OCIAttrGet`, `OCITransRollback`, `IsOracleContextHealthy`, or `ctx_to_close` destruction), and keep `guard.unlock()` before `pool->cv.notify_one()`.

## Edge Cases & Error Semantics

- **4-byte OCI `boolean` buffer**: `OCI_ATTR_TRANSACTION_IN_PROGRESS` writes a 4-byte OCI `boolean` (`ub4`), never a 1-byte C++ `bool`. Passing `ub4 tx_in_progress = 1; ub4 val_len = sizeof(tx_in_progress);` prevents stack corruption and fails safe (triggering rollback) if `OCIAttrGet` does not write the output value.
- **Unprivileged or older client fallback**: If `OCIAttrGet(..., OCI_ATTR_TRANSACTION_IN_PROGRESS, ...)` returns `OCI_ERROR` or `OCI_INVALID_HANDLE` on any Instant Client version, `HasSessionTransactionInProgress` returns `true` and executes `OCITransRollback` safely.
- **Unmarked server-side DML**: Even if a caller runs DML without calling `MarkTransactionDirty()`, Oracle's local `OCISession` attribute reflects the active transaction and triggers rollback on release.
- **Standalone non-pooled handle (`pool == nullptr`)**: When `oracle_connection_cache = false`, `pool` is `nullptr` and `~OracleContext()` calls `OCISessionEnd` directly, which rolls back any uncommitted server transaction automatically.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline unit surface | `make test-unit` | All unit tests pass without Instant Client installed |
| Pool lifecycle & write rollback parity | `test/integration_tests/test_connection_pool_lifecycle.test` and `test/integration_tests/oracle/write_rollback.test` (at chapter checkpoint) | Read-only checkouts reuse healthy sessions with zero release rollback RTT; aborted writes still roll back cleanly |

## Verification

```bash
clang-format --dry-run --Werror src/include/oracle_connection_manager.hpp src/oracle_connection_manager.cpp
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] Maps to R2: `OracleConnectionHandle` exposes `MarkTransactionDirty()` and `ClearTransactionDirty()` backed by `bool transaction_dirty = false;`.
- [ ] `~OracleConnectionHandle()` reads `OCI_ATTR_TRANSACTION_IN_PROGRESS` into a 4-byte `ub4` on `OCI_HTYPE_SESSION`, skipping `OCITransRollback` only when `!transaction_dirty`, `ctx->authp != nullptr`, `OCIAttrGet == OCI_SUCCESS`, and `tx_in_progress == 0`.
- [ ] `pool->lock` is never held across OCI calls or `OracleContext` destruction, and `ctx->last_used` plus `IsOracleContextHealthy(*ctx, false)` stay intact.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`) is evaluated locally in client OCI session state with zero network round-trip.
- Offline sandbox verification: `make lint` fails in `duckdb/Makefile` `format_venv` (`black==24.*` unavailable offline); verified via the documented `AGENTS.md` offline command `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && make tidy-check` (0 errors across all 16 files), `make release` (exit 0), and `make test-unit` (17 passed, 0 skipped). Live Oracle integration tests (`test_connection_pool_lifecycle.test`, `write_rollback.test`) remain deferred to the chapter checkpoint.
