---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t08"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Mark write and oracle_execute connections dirty before DML execution and clear after confirmed commit or rollback"
description: "Call MarkTransactionDirty() before OCIStmtExecute and ClearTransactionDirty() after confirmed commit or rollback in OracleWriteGlobalState and OracleExecuteFunction so zero-RTT read release never skips rollback on dirty write sessions."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on:
  - "zero-rtt-pool-catalog-and-binary-scans:t05"
read_set:
  - "src/storage/oracle_write.cpp:419-433"
  - "src/storage/oracle_write.cpp:760-786"
  - "src/oracle_functions.cpp:60-100"
files:
  - src/storage/oracle_write.cpp
  - src/oracle_functions.cpp
tests: []
estimated_loc: 35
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
tags: [oracle, write, transaction, rollback, pooling]
sources:
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteFinalize
    title: "Batched INSERT execution and commit lifecycle"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::OracleExecuteFunction
    title: "Direct DDL/DML execution entrypoint"
  - id: conn-mgr-hdr
    resource: repo:src/include/oracle_connection_manager.hpp::OracleConnectionHandle
    title: "Connection handle dirty-transaction API"
completed_at: 2026-12-11T16:32:26Z
---

# Mark write and oracle_execute connections dirty before DML execution and clear after confirmed commit or rollback

## Objective & Scope Boundary

Wire `OracleConnectionHandle::MarkTransactionDirty()` and `ClearTransactionDirty()` into both DML write entrypoints (`OracleWriteGlobalState` and `OracleExecuteFunction`)[^oracle-write][^oracle-funcs][^conn-mgr-hdr]. Failed or aborted write statements always trigger `OCITransRollback` on handle release, while cleanly committed writes return to the pool with zero extra rollback RTT.

Out of scope:
- Do not refactor write batching, `PlanInsert`, local-state formatting, or `OCI_COMMIT_ON_SUCCESS` fusion in `src/storage/oracle_write.cpp` (owned by Chapter 2 `write-pipeline-optimizer-and-parallel-scans`).
- Do not modify `PrepareOCIStatement` or `OCI_STRLS_CACHE_DELETE` DDL eviction landed by `encoding-reliability-and-cleanup`.

## Bounded Read Manifest

- `"src/storage/oracle_write.cpp:419-433"` — `OracleWriteGlobalState::RollbackUncommitted()`.
- `"src/storage/oracle_write.cpp:760-786"` — `OracleWriteGlobalState::ExecuteBatch()` and `OracleWriteFinalize()`.
- `"src/oracle_functions.cpp:60-100"` — `OracleExecuteFunction` connection acquisition, `OCIStmtExecute(..., OCI_COMMIT_ON_SUCCESS)`, and error handling.

## Symbol & Signature Contracts

1. **`src/storage/oracle_write.cpp`**:
   - In `OracleWriteGlobalState::ExecuteBatch(idx_t count)`:
     - Call `connection->MarkTransactionDirty();` immediately before `OCIStmtExecute(...)`.
     - Inside the error branch (`status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO`), capture `auto rb_status = OCITransRollback(ctx->svchp, ctx->errhp, OCI_DEFAULT);`: if `rb_status == OCI_SUCCESS`, call `connection->ClearTransactionDirty();` (keeping `connection->MarkUnusable();` unchanged).
   - In `OracleWriteGlobalState::RollbackUncommitted()`:
     - When `OCITransRollback(ctx->svchp, ctx->errhp, OCI_DEFAULT)` returns `OCI_SUCCESS`, call `connection->ClearTransactionDirty();` (keeping `connection->MarkUnusable();` unchanged).
   - In `OracleWriteFinalize(OracleWriteGlobalState &gstate)`:
     - Immediately after `CheckOCIError(OCITransCommit(ctx->svchp, ctx->errhp, OCI_DEFAULT), ctx->errhp, "OCITransCommit");` succeeds, call `gstate.connection->ClearTransactionDirty();` alongside `gstate.MarkCommitted();`.
2. **`src/oracle_functions.cpp`**:
   - In `OracleExecuteFunction`:
     - Immediately before `status = OCIStmtExecute(ctx->svchp, stmthp.get(), ctx->errhp, 1, 0, nullptr, nullptr, OCI_COMMIT_ON_SUCCESS);`, call `conn_handle->MarkTransactionDirty();`.
     - Immediately after `CheckOCIError(status, ctx->errhp, "Failed to execute OCI statement");` returns without throwing, call `conn_handle->ClearTransactionDirty();`.

## Edge Cases & Error Semantics

- **Failed `oracle_execute` statement (for example PL/SQL block raising after partial DML)**: `CheckOCIError` throws before `ClearTransactionDirty()` runs, leaving `transaction_dirty == true` so `~OracleConnectionHandle()` guarantees `OCITransRollback` before pool return.
- **Failed `OCITransCommit` in `OracleWriteFinalize`**: Catch block invokes `gstate.RollbackUncommitted()`, leaving `transaction_dirty == true` if rollback fails and marking the connection unusable.
- **Successful `INSERT` commit or `oracle_execute` auto-commit**: `ClearTransactionDirty()` clears the flag so `~OracleConnectionHandle()` sees `!transaction_dirty` and `tx_in_progress == 0`, returning the connection cleanly with zero release rollback RTT.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline execute failure surface | `./build/release/test/unittest "test/unit_tests/test_execute_failures.test"` and `make test-unit` | All unit tests pass without Instant Client installed |
| Live write commit & rollback isolation | `test/integration_tests/oracle/{write,write_rollback}.test` (at chapter checkpoint) | Committed writes reuse sessions cleanly; failed writes leave zero partial rows on subsequent queries |

## Verification

```bash
clang-format --dry-run --Werror src/storage/oracle_write.cpp src/oracle_functions.cpp
make release
make lint
./build/release/test/unittest "test/unit_tests/test_execute_failures.test"
make test-unit
```

## Acceptance Criteria

- [ ] Maps to R2: `OracleWriteGlobalState::ExecuteBatch()` and `OracleExecuteFunction()` call `MarkTransactionDirty()` before `OCIStmtExecute`.
- [ ] `OracleWriteFinalize()`, `RollbackUncommitted()` (on `OCI_SUCCESS`), `ExecuteBatch()` error rollback (on `OCI_SUCCESS`), and `OracleExecuteFunction()` (after successful `OCI_COMMIT_ON_SUCCESS`) call `ClearTransactionDirty()`.
- [ ] Failed DML / failed commit paths leave `transaction_dirty == true` so `~OracleConnectionHandle()` rolls back uncommitted work.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- Keeping `t08` scoped to dirty-transaction marking lets Chapter 1 pass `make integration` (`write_rollback.test` and `oracle_execute` error paths) before Chapter 2 begins write-pipeline refactoring.
- Offline verification caveats: `make release` required `CCACHE_DISABLE=1` in the read-only sandbox cache; `make lint` failed in `duckdb/Makefile:format_venv` (`black==24.*` unavailable offline), so formatting was verified via `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp` (exit `0`); `make tidy-check` hit an LLVM 21 `clang-tidy` crash (`bugprone-argument-comment`) on unrelated `src/storage/oracle_schema_entry.cpp`, while targeted `clang-tidy` against `src/storage/oracle_write.cpp` and `src/oracle_functions.cpp` exited `0` with zero project diagnostics.
- Live Oracle commit/rollback integration tests (`test/integration_tests/oracle/{write,write_rollback}.test`) remain deferred to the chapter checkpoint.
