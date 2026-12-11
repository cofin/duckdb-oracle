---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t05"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Add selective column rebind, cross-chunk buffering, final OCI_COMMIT_ON_SUCCESS fusion, and async double-buffered write execute"
description: "Upgrade OracleWriteGlobalState with geometric buffer growth preserving staged rows, selective per-column OCIBindByPos rebinding, cross-chunk buffering up to max_batch_size, final-batch OCI_COMMIT_ON_SUCCESS commit fusion in OracleWriteFinalize, MarkTransactionDirty/ClearTransactionDirty lifecycle, and double-buffered async execution on sustained multi-batch loads."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "write-pipeline-optimizer-and-parallel-scans:t03"
read_set:
  - "src/include/oracle_write.hpp:1-90"
  - "src/storage/oracle_write.cpp:400-630"
  - "src/storage/oracle_write.cpp:740-786"
  - "src/include/oracle_connection_manager.hpp:57-76"
  - "test/integration_tests/oracle/streaming.test:102-129"
  - "test/integration_tests/oracle/write_rollback.test:43-80"
files:
  - src/include/oracle_write.hpp
  - src/storage/oracle_write.cpp
tests: []
estimated_loc: 245
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
last_verified_at: null
last_verified_commit: null
verification_evidence: null
created_at: 2026-12-11T01:56:26Z
updated_at: 2026-12-11T01:56:26Z
commit: d90772d
sources:
  - id: oracle-write-hdr
    resource: repo:src/include/oracle_write.hpp::OracleWriteGlobalState
    title: "Batched INSERT global write state header"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteFinalize
    title: "Batched INSERT array bind and commit pipeline"
  - id: conn-mgr-hdr
    resource: repo:src/include/oracle_connection_manager.hpp::OracleConnectionHandle
    title: "Connection handle dirty-transaction tracking interface"
  - id: streaming-tests
    resource: repo:test/integration_tests/oracle/streaming.test
    title: "Streaming write array-bound instrumentation assertions"
tags: [oracle, write, batching, commit-fusion, async, performance]
completed_at: 2026-12-11T17:11:34Z
---

# Add selective column rebind, cross-chunk buffering, final OCI_COMMIT_ON_SUCCESS fusion, and async double-buffered write execute

## Objective & Scope Boundary

Complete the high-throughput execution engine inside `OracleWriteGlobalState` and `OracleWriteFinalize`[^oracle-write-hdr][^oracle-write][^conn-mgr-hdr][^streaming-tests]. Add double-buffered `OracleWriteBufferSet` storage, geometric variable-length buffer growth preserving staged rows, selective per-column `OCIBindByPos` rebinding, and cross-chunk buffering up to `max_batch_size`. Fuse final-batch flushes with `OCI_COMMIT_ON_SUCCESS` (-1 RTT per `INSERT`), track `MarkTransactionDirty()` / `ClearTransactionDirty()`, and pipeline sustained multi-batch writes (`write_batches >= 2`) on an async worker.

Out of scope: changing `OracleWritePrepareChunk` formatting semantics (completed in `t03`) or modifying `PhysicalOracleInsert` (owned by `t08`).

## Bounded Read Manifest

- `"src/include/oracle_write.hpp:1-90"`
- `"src/storage/oracle_write.cpp:400-630"`
- `"src/storage/oracle_write.cpp:740-786"`
- `"src/include/oracle_connection_manager.hpp:57-76"`
- `"test/integration_tests/oracle/streaming.test:102-129"`
- `"test/integration_tests/oracle/write_rollback.test:43-80"`

## Symbol & Signature Contracts

1. In `src/include/oracle_write.hpp`:
   - Include `<array>`, `<condition_variable>`, `<exception>`, and `<thread>`.
   - Define `OracleWriteBufferSet`:
     ```cpp
     struct OracleWriteBufferSet {
         std::vector<OracleWriteColumnBuffer> columns;
         idx_t staged_rows = 0;
     };
     ```
   - Organize `OracleWriteGlobalState` strictly `public:` -> `private:` (private helper methods above data members), preserving RAII destruction order (members destroyed bottom-to-top):
     - Public methods:
       - `OracleWriteGlobalState(std::shared_ptr<OracleConnectionHandle> conn, const string &query, idx_t max_batch_size, idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS);`
       - `~OracleWriteGlobalState();`
       - `void SinkFormatted(const OracleWriteBindData &bind_data, const OracleWriteLocalState &lstate);`
       - `void FinalizeAndCommit();`
       - `void RollbackUncommitted() noexcept;`
       - `bool ShouldCommit() const;` / `void MarkUncommittedWork();` / `void MarkCommitted();`
     - Private helper methods:
       - `void EnsureBufferSetInitialized(idx_t buf_idx, const OracleWriteBindData &bind_data);`
       - `void EnsureColumnCapacity(OracleWriteColumnBuffer &col_buf, const OracleWriteColumnPlan &plan, size_t required_size, idx_t staged_rows);`
       - `void BindBufferSetIfNeeded(idx_t buf_idx);`
       - `void StageRows(idx_t buf_idx, const OracleWriteBindData &bind_data, const OracleWriteLocalState &lstate, idx_t src_offset, idx_t row_count);`
       - `void FlushBufferSet(idx_t buf_idx, bool allow_async, ub4 execute_mode);`
       - `void ExecuteBoundStatement(OCIError *errhp, idx_t count, ub4 execute_mode);`
       - `void WaitForAsyncWorkerLocked(bool rethrow_error);`
       - `void StopAsyncWorkerNoThrow() noexcept;`
       - `void AsyncWorkerLoop();`
     - Private data members in strict RAII destruction order (declared top-to-bottom, destroyed bottom-to-top):
       1. `std::shared_ptr<OracleConnectionHandle> connection;` (destroyed last so `envhp`/`svchp`/`errhp` outlive every OCI handle and descriptor)
       2. `OCIHandlePtr<OCIError> worker_errhp;` (dedicated error handle allocated on `ctx->envhp` for the async worker thread)
       3. `std::array<OracleWriteBufferSet, 2> buffer_sets;` (owns `OCIDateTimeArray` descriptors, destroyed while `envhp` is alive)
       4. `OCIStmtPtr stmthp;` (released via `OCIStmtRelease` before `connection` returns to pool)
       5. Cached bind metadata for rebind (`vector<OracleWriteColumnPlan> active_plans;`)
       6. Synchronization and state (`std::mutex sink_lock;`, `bool has_uncommitted_work = false;`, `bool committed = false;`, `bool aborted = false;`, `bool has_datetime_columns = false;`, `idx_t max_batch_size = STANDARD_VECTOR_SIZE;`, `idx_t active_buffer_idx = 0;`, `idx_t last_bound_buffer_idx = DConstants::INVALID_INDEX;`, `idx_t submitted_batches = 0;`)
       7. Async worker state (destroyed first; worker thread also joined first inside `~OracleWriteGlobalState()`):
          - `std::mutex worker_lock;`
          - `std::condition_variable worker_cv;`
          - `std::thread worker_thread;`
          - `bool worker_started = false;`
          - `bool worker_busy = false;`
          - `bool worker_stop = false;`
          - `idx_t worker_pending_rows = 0;`
          - `ub4 worker_pending_mode = OCI_DEFAULT;`
          - `std::exception_ptr worker_exception;`
2. In `src/storage/oracle_write.cpp`:
   - **Geometric buffer growth preserving staged rows (`EnsureColumnCapacity`)**:
     - Initial `element_size` for `SQLT_CHR`/`SQLT_BIN` starts at `64` bytes (4-byte aligned).
     - When `required_size > col_buf.element_size`:
       - Compute `size_t doubled = col_buf.element_size > 0 ? col_buf.element_size * 2 : 64;`
       - Compute `size_t aligned = (required_size + 3) & ~size_t(3);`
       - `size_t new_size = MinValue<size_t>(MaxValue<size_t>(doubled, aligned), static_cast<size_t>(NumericLimits<ub2>::Maximum()));`
       - Allocate `std::vector<char> grown(max_batch_size * new_size);`
       - Copy any `staged_rows` already written into `col_buf.char_buffer`: for `r = 0..staged_rows - 1`, if `col_buf.indicators[r] == 0 && col_buf.lengths[r] > 0`, `memcpy(grown.data() + r * new_size, col_buf.char_buffer.data() + r * col_buf.element_size, col_buf.lengths[r])`.
       - Swap `col_buf.char_buffer.swap(grown);`, update `col_buf.element_size = new_size;`, and set `col_buf.needs_rebind = true;`.
   - **Selective column rebind (`BindBufferSetIfNeeded`)**:
     - Must be called ONLY when the async worker is idle (after `WaitForAsyncWorkerLocked(true)`).
     - If `buf_idx != last_bound_buffer_idx`: bind every column in `buffer_sets[buf_idx]` to `stmthp` (switching pointers from the other buffer set) and clear `col_buf.needs_rebind = false` on each column.
     - If `buf_idx == last_bound_buffer_idx`: call `OCIBindByPos` + optional `SQLCS_NCHAR`/`OCI_CHARSET_AL32UTF8` attrs + `OCIBindArrayOfStruct` ONLY for columns where `col_buf.needs_rebind == true`, then clear `col_buf.needs_rebind = false`.
     - Set `last_bound_buffer_idx = buf_idx;` and record total allocated buffer bytes across active buffer sets via `OracleDebugRecordWriteBufferBytes`.
   - **Cross-chunk buffering up to `max_batch_size` (`SinkFormatted`)**:
     - Acquire `sink_lock`. If `lstate.row_count == 0`, return immediately.
     - Loop `idx_t src_offset = 0; while (src_offset < lstate.row_count)`:
       - Let `auto &active = buffer_sets[active_buffer_idx];`.
       - If `active.staged_rows == max_batch_size`:
         - Buffer is full and MORE rows have arrived -> call `FlushBufferSet(active_buffer_idx, /*allow_async=*/true, OCI_DEFAULT);`.
         - Note: if async dispatch ran, `active_buffer_idx` flips to `1 - active_buffer_idx` (whose `staged_rows == 0`); if synchronous, `active.staged_rows` resets to `0`.
       - Let `auto &target = buffer_sets[active_buffer_idx];`.
       - `EnsureBufferSetInitialized(active_buffer_idx, bind_data);`
       - `idx_t space = max_batch_size - target.staged_rows;`
       - `idx_t copy_count = MinValue<idx_t>(space, lstate.row_count - src_offset);`
       - Grow any variable-length column whose `lstate.columns[c].max_len > target.columns[c].element_size` via `EnsureColumnCapacity(..., target.staged_rows)`. If `has_datetime_columns` is true (any column uses `DATETIME_BINARY`), call `WaitForAsyncWorkerLocked(true)` BEFORE `StageRows` so `OCIDateTimeConstruct(ctx->authp, ctx->errhp, ...)` never accesses `ctx->authp` (`OCISession*`) concurrently while the worker executes `OCIStmtExecute` on `ctx->svchp` (off-lock `OracleWritePrepareChunk` still overlaps 100% with background execution). Then call `StageRows(active_buffer_idx, bind_data, lstate, src_offset, copy_count)`.
       - `target.staged_rows += copy_count; src_offset += copy_count;`
     - Do NOT flush eagerly when `target.staged_rows == max_batch_size` at the end of `SinkFormatted` — leave it buffered so `FinalizeAndCommit()` can fuse the final flush with `OCI_COMMIT_ON_SUCCESS`.
   - **Async multi-batch execute (`FlushBufferSet`)**:
     - Always call `WaitForAsyncWorkerLocked(true)` FIRST so any previous background execute completes and any error throws immediately before touching `stmthp`.
     - `BindBufferSetIfNeeded(buf_idx);`
     - `idx_t iter_count = buffer_sets[buf_idx].staged_rows;`
     - `connection->MarkTransactionDirty();`
     - `MarkUncommittedWork();`
     - `submitted_batches++;`
     - If `allow_async && execute_mode == OCI_DEFAULT && submitted_batches >= 2`:
       - Lazily allocate `worker_errhp` (on `ctx->envhp`) and spawn `worker_thread(&OracleWriteGlobalState::AsyncWorkerLoop, this)` if `!worker_started`.
       - Under `worker_lock`: set `worker_pending_rows = iter_count; worker_pending_mode = OCI_DEFAULT; worker_busy = true;`, notify `worker_cv`.
       - Flip `active_buffer_idx = 1 - buf_idx;` and reset `buffer_sets[active_buffer_idx].staged_rows = 0;`.
     - Else (first batch or `OCI_COMMIT_ON_SUCCESS`):
       - Run `ExecuteBoundStatement(ctx->errhp, iter_count, execute_mode);` synchronously.
       - Reset `buffer_sets[buf_idx].staged_rows = 0;`.
   - **Thread-safe `ExecuteBoundStatement(OCIError *errhp, idx_t count, ub4 execute_mode)`**:
     - Invoked on both the main thread (passing `ctx->errhp`) and `worker_thread` (passing `worker_errhp.get()`).
     - Calls ONLY `OCIStmtExecute(ctx->svchp, stmthp.get(), errhp, static_cast<ub4>(count), 0, nullptr, nullptr, execute_mode)`, `OracleDebugRecordWriteExecute(count)`, and `CheckOCIError(status, errhp, "OCIStmtExecute Insert")`.
     - Never calls `OCITransRollback`, `connection->MarkUnusable()`, or `connection->ClearTransactionDirty()` inline — all rollback and connection-health mutation stay strictly on the main thread inside `RollbackUncommitted()` after joining `worker_thread` (triggered by `OracleWriteSinkFormatted`'s `try/catch` or `FinalizeAndCommit`'s `try/catch`).
   - **Final commit fusion (`OracleWriteGlobalState::FinalizeAndCommit` & `OracleWriteFinalize`)**:
     - Acquire `sink_lock`.
     - Call `WaitForAsyncWorkerLocked(true)` (if the worker threw, call `RollbackUncommitted()` and rethrow).
     - Let `idx_t remaining = buffer_sets[active_buffer_idx].staged_rows;`.
     - If `remaining > 0`:
       - Try: `FlushBufferSet(active_buffer_idx, /*allow_async=*/false, OCI_COMMIT_ON_SUCCESS);` -> `MarkCommitted();` -> `connection->ClearTransactionDirty();`.
       - Catch `...`: `RollbackUncommitted(); throw;`.
     - Else if `ShouldCommit()`:
       - Defensive fallback if prior batches were flushed with `OCI_DEFAULT` and no trailing rows remain: run `OCITransCommit`, `MarkCommitted()`, and `connection->ClearTransactionDirty()` (or `RollbackUncommitted()` on error).
     - `OracleWriteFinalize(OracleWriteGlobalState &gstate)` simply calls `gstate.FinalizeAndCommit();`.
   - **Rollback & Destructor (`RollbackUncommitted` & `~OracleWriteGlobalState`)**:
     - `~OracleWriteGlobalState()` calls `StopAsyncWorkerNoThrow()` FIRST, then `RollbackUncommitted()`.
     - `RollbackUncommitted()` stops the async worker first if still busy, then if `connection && has_uncommitted_work && !committed`, sets `aborted = true;`, runs `OCITransRollback(ctx->svchp, ctx->errhp, OCI_DEFAULT)`, resets `has_uncommitted_work = false;`, and marks `connection->MarkUnusable()` on rollback failure (or `connection->ClearTransactionDirty()` on clean rollback while still marking unusable if `OCIStmtExecute` failed on a bad session, preserving `write_rollback.test` behavior).

## Edge Cases & Error Semantics

- **`streaming.test` exact bounds**: Inserting 10 rows with `oracle_array_size = 3` flushes `3`, `3`, `3` via `OCI_DEFAULT` and `1` via `OCI_COMMIT_ON_SUCCESS`, producing `write_execute_calls == 4 >= 4` and `max_write_iters == 3 <= 3`[^streaming-tests].
- **Exact multiple of `max_batch_size` (e.g., 256 rows with `oracle_array_size = 256`)**: `SinkFormatted` buffers all 256 rows; `FinalizeAndCommit` executes all 256 rows with `OCI_COMMIT_ON_SUCCESS` in 1 total RTT (zero separate `OCITransCommit` RTT).
- **Empty `INSERT` (0 rows)**: `FinalizeAndCommit` executes 0 OCI calls, leaves `connection`'s `transaction_dirty == false`, and releases the pooled connection with zero rollback RTT.
- **Mid-stream error on async batch (`write_rollback.test` row 2050 `ORA-00001`)**: `AsyncWorkerLoop` catches the `IOException` into `worker_exception` without terminating the process; the next `FlushBufferSet` or `FinalizeAndCommit` joins the worker, calls `RollbackUncommitted()`, and rethrows the exact `ORA-00001` error so all earlier batches roll back atomically and subsequent inserts succeed on fresh/healthy pooled connections.
- **Zero `OCIError`, `OCISession`, or `OCIStmt` data race**: the background worker exclusively uses `worker_errhp` and runs `OCIStmtExecute` only while `worker_busy == true`; the main thread never calls `OCIBindByPos`, `OCIStmtExecute`, `OCITransCommit`, `OCITransRollback`, or `OCIDateTimeConstruct(ctx->authp, ...)` while `worker_busy == true` (for non-datetime tables it stages into the inactive `OracleWriteBufferSet`, and for all tables off-lock `OracleWritePrepareChunk` overlaps with background `OCIStmtExecute`).

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean compile, `clang-format` and `clang-tidy` exit `0` |
| Offline unit suite | `make test-unit` | All unit tests pass without Instant Client installed |
| Streaming write bounds | `INSERT` 10 rows with `oracle_array_size = 3` | `write_execute_calls >= 4`, `max_write_iters <= 3`, `write_buffer_bytes > 0` (live in Chapter 3) |
| Cross-chunk batching & commit fusion | Multiple small chunks totaling `<= 256` rows | Single `OCIStmtExecute(..., OCI_COMMIT_ON_SUCCESS)` RTT (live in Chapter 3) |
| Multi-batch async rollback | 4096-row `INSERT` failing at row 2050 with `ORA-00001` | Exact `ORA-00001` propagated, 0 rows committed, subsequent `INSERT` succeeds (live in Chapter 3) |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_write.hpp src/storage/oracle_write.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] Variable-length write buffers grow geometrically from `64B` while preserving already-staged rows, and `BindBufferSetIfNeeded` rebinds only columns whose buffer grew when staying on the same buffer set.
- [ ] Partial chunks buffer across `SinkFormatted` calls up to `max_batch_size`, flushing `OCI_DEFAULT` only when incoming rows exceed capacity and fusing final buffered rows with `OCI_COMMIT_ON_SUCCESS` in `FinalizeAndCommit`.
- [ ] Sustained multi-batch writes (`submitted_batches >= 2`) pipeline execution via a dedicated `worker_errhp` async worker thread cleanly joined before rebind, commit, rollback, or destructor teardown.
- [ ] `OracleWriteGlobalState` calls `connection->MarkTransactionDirty()` before execute and `connection->ClearTransactionDirty()` after commit, with RAII member destruction order preserved.
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verified with `clang-format --dry-run --Werror src/include/oracle_write.hpp src/storage/oracle_write.cpp`, `CCACHE_DISABLE=1 make tidy-check` (16/16 files clean), and `CCACHE_DISABLE=1 make release && make test-unit` (17/17 passed, 0 skipped).
- Caveat: `make format-check` could not run inside the offline sandbox (pip tried to fetch `black==24.*`), and `$HOME/.cache/ccache` is read-only in the sandbox, so verification used direct `clang-format --dry-run --Werror` + `CCACHE_DISABLE=1 make tidy-check` per `AGENTS.md`.
- Caveat: Live Oracle integration paths (`streaming.test` exact bounds, cross-chunk `OCI_COMMIT_ON_SUCCESS` fusion, and `write_rollback.test` multi-batch async `ORA-00001` rollback) require a live Oracle container and remain unverified until Chapter 3 `make integration`.
- Note: `FinalizeAndCommit()` unlocks `sink_lock` before invoking `RollbackUncommitted()` in its catch handler to avoid recursive mutex deadlock while keeping `RollbackUncommitted()` thread-safe for concurrent callers. Both `RollbackUncommitted()` and `StopAsyncWorkerNoThrow()` wrap lock/join operations in `try/catch` to satisfy `noexcept` and `clang-tidy` `bugprone-exception-escape`.
