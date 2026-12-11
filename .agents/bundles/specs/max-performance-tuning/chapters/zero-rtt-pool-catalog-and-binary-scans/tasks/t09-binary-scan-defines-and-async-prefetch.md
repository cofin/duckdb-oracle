---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t09"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Switch scan defines to native binary OCI types, execute initial fetch via OCIStmtExecute(iters = fetch_size), and add double-buffered async prefetch thread"
description: "Refactor OracleScanState into double-buffered OracleScanBufferSlot buffers with strict RAII teardown order, define BIGINT/FLOAT/DOUBLE/DATE/DECIMAL/TIMESTAMP* natively, run initial fetch via OCIStmtExecute(iters = fetch_size), and activate a background OCI_THREADED prefetch thread after two full batches."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "zero-rtt-pool-catalog-and-binary-scans:t01"
  - "zero-rtt-pool-catalog-and-binary-scans:t06"
  - "zero-rtt-pool-catalog-and-binary-scans:t07"
read_set:
  - "src/include/oracle_table_function.hpp:17-75"
  - "src/oracle_scan.cpp:64-96"
  - "src/oracle_scan.cpp:545-759"
  - "src/include/oracle_type_conversion.hpp:1-31"
  - "src/oracle_type_conversion.cpp:1-40"
  - "test/integration_tests/oracle/streaming.test:130-150"
files:
  - src/include/oracle_table_function.hpp
  - src/oracle_scan.cpp
  - src/include/oracle_type_conversion.hpp
  - src/oracle_type_conversion.cpp
tests: []
estimated_loc: 250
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
tags: [oracle, scan, binary-defines, async-prefetch, performance]
sources:
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleScanState
    title: "Scan bind data and global scan state definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan define setup, cursor execution, and chunk fetch loop"
  - id: type-conv-hdr
    resource: repo:src/include/oracle_type_conversion.hpp
    title: "Binary column batch conversion API"
  - id: streaming-tests
    resource: repo:test/integration_tests/oracle/streaming.test
    title: "Streaming fetch and write array-bound instrumentation assertions"
  - id: sibling-spec
    resource: repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md
    title: "Prerequisite specification establishing PrepareOCIStatement, OCIStmtPtr, SQLT_CHR/SQLCS_NCHAR, and ComputeOracleFetchBufferSize"
completed_at: 2026-12-11T16:43:07Z
---

# Switch scan defines to native binary OCI types, execute initial fetch via OCIStmtExecute(iters = fetch_size), and add double-buffered async prefetch thread

## Objective & Scope Boundary

Complete R5 on the scan hot path by switching `OracleInitGlobal` defines to native binary OCI types (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, `SQLT_NUM`, `OCIDateTimeArray`) and fusing initial execution with Batch 1 fetch via `OCIStmtExecute(..., iters = fetch_size)`[^table-func-hdr][^oracle-scan][^streaming-tests]. Run branchless OR-reduction indicator checks (`ind_mask |= inds[r]`) before `ORA-01406` validation, pass `OracleColumnBatch` into `PopulateOracleOutputColumn`, and add a double-buffered background prefetch thread activating after two full batches (`full_batches >= 2`) with strict RAII teardown order[^type-conv-hdr].

Out of scope:
- Do not duplicate `PrepareOCIStatement`, `ApplyScanStatementAttributes`, `SQLCS_NCHAR` attribute ordering, `OracleDebugEnabled()`, or `ComputeOracleFetchBufferSize` landed by `encoding-reliability-and-cleanup`[^sibling-spec].
- Do not add `OracleOptimizerExtension` fields on `OracleBindData`, `OracleInitLocal`, or `MaxThreads() > 1` parallel scanning (owned by Chapter 2 `write-pipeline-optimizer-and-parallel-scans`).

## Bounded Read Manifest

- `"src/include/oracle_table_function.hpp:17-75"` — `OracleBindData` and `OracleScanState` declarations.
- `"src/oracle_scan.cpp:64-96"` — `OracleBindData::Copy` and `OracleBindData::Equals`.
- `"src/oracle_scan.cpp:545-759"` — `OracleInitGlobal` define loop and `OracleQueryFunction` execute/fetch/populate loop.
- `"test/integration_tests/oracle/streaming.test:130-150"` — `fetch_calls >= 4`, `max_rows_per_fetch <= 3`, and `scan_buffer_bytes > 0` assertions.

## Symbol & Signature Contracts

1. **`src/include/oracle_table_function.hpp`**:
   - Add `#include "oracle_utils.hpp"`, `#include <array>`, `#include <condition_variable>`, `#include <mutex>`, and `#include <thread>`.
   - Add `struct OracleScanDefinePlan` and `struct OracleScanBufferSlot`:
     ```cpp
     struct OracleScanDefinePlan {
         ub2 define_type = SQLT_CHR;
         ub4 element_size = 0;
         ub4 datetime_dtype = 0;
         ub1 charset_form = SQLCS_IMPLICIT;
     };

     struct OracleScanBufferSlot {
         vector<vector<char>> buffers;
         vector<OCIDateTimeArray> datetime_arrays;
         vector<vector<sb2>> indicators;
         vector<vector<ub2>> return_lens;
         sword fetch_status = OCI_SUCCESS;
         ub4 rows_fetched = 0;
         bool truncation_ora1406 = false;
         bool has_error = false;
         string error_message;
         bool allocated = false;
     };
     ```
   - Update `OracleScanState` keeping `public:` methods before data members and **strictly preserving RAII destruction order** (members destroy bottom-to-top):
     - Public constructor/destructor/methods:
       - `OracleScanState() = default;` (remove unused `column_count` parameter; update `make_uniq<OracleScanState>()` in `OracleInitGlobal`)
       - `~OracleScanState() override;` (joins `prefetch_thread` first via `StopPrefetchThread()`)
       - `void AllocateBufferSlot(idx_t slot_idx);`
       - `void BindSlotDefines(idx_t slot_idx);`
       - `void StartPrefetchForSlot(idx_t slot_idx);`
       - `void WaitForPrefetch();`
       - `void StopPrefetchThread() noexcept;`
       - `idx_t MaxThreads() const override { return 1; }`
     - Data members in exact RAII teardown order:
       1. `std::shared_ptr<OracleConnectionHandle> conn_handle;` (destroyed LAST — keeps `OCIEnv` / `OCISvcCtx` / `OCIError` alive)
       2. `OCIHandlePtr<OCIError> worker_err;` (dedicated worker error handle, destroyed before `conn_handle`)
       3. `std::array<OracleScanBufferSlot, 2> slots;` (byte buffers and `OCIDateTimeArray`s destroyed AFTER `stmt` and BEFORE `conn_handle`)
       4. `OCIStmtPtr stmt;` (unique ownership via `PrepareOCIStatement`, destroyed BEFORE `slots` and `conn_handle` so `OCIStmtRelease` runs against live handles and buffers)
       5. `OCIError *err = nullptr;`
       6. `vector<OCIDefine *> defines;` (preserved across double-buffer rebinds — never manually freed)
       7. `vector<OracleScanDefinePlan> define_plans;`
       8. `vector<idx_t> column_mapping;`, `vector<idx_t> active_bind_cols;`, `vector<idx_t> output_to_active_idx;`, `vector<string> active_col_names;`, `vector<string> active_oracle_types;`, `string executed_query;`
       9. `idx_t fetch_size = STANDARD_VECTOR_SIZE;`, `idx_t full_batches = 0;`, `bool executed = false;`, `bool finished = false;`, `bool prefetch_pending = false;` (main-thread-owned flag tracking an unconsumed prefetched buffer)
       10. Async synchronization members declared LAST: `std::mutex prefetch_mutex;`, `std::condition_variable prefetch_cv;`, `std::thread prefetch_thread;`, `bool prefetch_worker_started = false;`, `bool prefetch_in_flight = false;` (accessed strictly under `prefetch_mutex`), `bool prefetch_stop = false;`, `idx_t prefetch_target_slot = 1;`
2. **`src/oracle_scan.cpp`**:
   - Keep `#include "oracle_table_function.hpp"` first and keep TU-private helpers inside `namespace { ... }` per `cpp-code`:
     - **`ChooseScanDefinePlan(const LogicalType &target_type, ub2 oracle_oci_type, const string &oracle_type_name, ub4 fallback_size, ub1 charset_form)`**:
       - `LogicalTypeId::BIGINT` -> `{SQLT_INT, sizeof(int64_t), 0, SQLCS_IMPLICIT}`
       - `LogicalTypeId::FLOAT` -> `{SQLT_BFLOAT, sizeof(float), 0, SQLCS_IMPLICIT}`
       - `LogicalTypeId::DOUBLE` -> `{SQLT_BDOUBLE, sizeof(double), 0, SQLCS_IMPLICIT}`
       - `LogicalTypeId::DECIMAL` -> `{SQLT_NUM, 21, 0, SQLCS_IMPLICIT}`
       - `LogicalTypeId::TIMESTAMP` / `LogicalTypeId::TIMESTAMP_TZ`:
         - `oracle_oci_type == SQLT_DAT || (oracle_oci_type == 0 && oracle_type_name == "DATE")` -> `{SQLT_DAT, 7, 0, SQLCS_IMPLICIT}`
         - `oracle_oci_type == SQLT_TIMESTAMP` -> `{SQLT_TIMESTAMP, sizeof(OCIDateTime *), OCI_DTYPE_TIMESTAMP, SQLCS_IMPLICIT}`
         - `oracle_oci_type == SQLT_TIMESTAMP_TZ` -> `{SQLT_TIMESTAMP_TZ, sizeof(OCIDateTime *), OCI_DTYPE_TIMESTAMP_TZ, SQLCS_IMPLICIT}`
         - `oracle_oci_type == SQLT_TIMESTAMP_LTZ` -> `{SQLT_TIMESTAMP_LTZ, sizeof(OCIDateTime *), OCI_DTYPE_TIMESTAMP_LTZ, SQLCS_IMPLICIT}`
         - fallback -> `{SQLT_CHR, fallback_size, 0, SQLCS_IMPLICIT}`
       - `LogicalTypeId::BLOB` -> `{SQLT_BIN, fallback_size, 0, SQLCS_IMPLICIT}`
       - default (`VARCHAR` including `oracle_number_as = 'VARCHAR'`, `JSON`, `LIST`/`VECTOR`, `GEOMETRY`) -> `{SQLT_CHR, fallback_size, 0, charset_form}`
     - **`FormatOCIErrorMessage(sword status, OCIError *errhp, const string &msg)`**: extracts `OCIErrorGet` text cleanly on the worker thread without throwing across `std::thread` boundaries.
   - **`OracleBindData::Equals`**: also compare `oci_types == other_bind_data.oci_types`.
   - **`OracleScanState::AllocateBufferSlot(idx_t slot_idx)`**:
     - If `slots[slot_idx].allocated`, return immediately.
     - Resize `buffers`, `datetime_arrays`, `indicators`, `return_lens` to `define_plans.size()`.
     - For each column `i`: resize `indicators[i]` and `return_lens[i]` to `fetch_size`; if `define_plans[i].datetime_dtype != 0`, construct `OCIDateTimeArray(ctx->envhp, ctx->errhp, define_plans[i].datetime_dtype, fetch_size)`; else resize `buffers[i]` to `static_cast<size_t>(define_plans[i].element_size) * static_cast<size_t>(fetch_size)`.
     - Set `slots[slot_idx].allocated = true`.
   - **`OracleScanState::BindSlotDefines(idx_t slot_idx)`**:
     - Runs exclusively on the main thread when no worker fetch is in flight.
     - For each column `i`: pick `valuep` (`slot.datetime_arrays[i].Data()` when `datetime_dtype != 0`, else `slot.buffers[i].data()`), pass preserved `&defines[i]` (non-null on subsequent rebinds so OCI reuses the existing define handle in-place), call `OCIDefineByPos`, apply `ApplyNCharDefineAttributes(defines[i], err)` when `plan.define_type == SQLT_CHR && plan.charset_form == SQLCS_NCHAR`, and call `OCIDefineArrayOfStruct(defines[i], err, plan.element_size, sizeof(sb2), sizeof(ub2), 0)`.
   - **`OracleScanState::StartPrefetchForSlot(idx_t slot_idx)` / `WaitForPrefetch()` / `StopPrefetchThread()`**:
     - On first activation (`!prefetch_worker_started`): allocate `worker_err` via `OCIHandleAlloc(ctx->envhp, ..., OCI_HTYPE_ERROR)` wrapped in `OCIHandlePtr<OCIError>`, allocate `slots[1]` via `AllocateBufferSlot(1)`, and start `prefetch_thread` running a wait loop under `prefetch_mutex`.
     - Caller calls `BindSlotDefines(slot_idx)` BEFORE acquiring `prefetch_mutex`, setting `prefetch_target_slot = slot_idx; prefetch_in_flight = true;`, notifying `prefetch_cv`, and setting main-thread `prefetch_pending = true;`.
     - `WaitForPrefetch()`: locks `prefetch_mutex`, waits on `prefetch_cv` until `!prefetch_in_flight`, releases the lock, and sets main-thread `prefetch_pending = false;`.
     - Worker thread (wrapped in `try { ... } catch (const std::exception &ex) { ... } catch (...) { ... }` so no exception escapes `std::thread`): resets `slot` status fields (`has_error`, `error_message`, `truncation_ora1406`, `rows_fetched`, `fetch_status`) at the start of each cycle. Runs `OCIStmtFetch2(stmt.get(), worker_err.get(), static_cast<ub4>(fetch_size), OCI_FETCH_NEXT, 0, OCI_DEFAULT)` and queries `OCI_ATTR_ROWS_FETCHED` via `worker_err.get()`. Records `truncation_ora1406` (`ORA-01406`) or captures `has_error` and `error_message` on hard OCI errors or caught exceptions, then acquires `prefetch_mutex`, clears `prefetch_in_flight = false`, and notifies `prefetch_cv`.
     - `StopPrefetchThread() noexcept`: under `prefetch_mutex`, sets `prefetch_stop = true`, notifies `prefetch_cv`, releases lock, and joins `prefetch_thread` if `joinable()`.
   - **`OracleInitGlobal`**:
     - Populate `state->define_plans`: for `active_bind_cols.empty()`, push one dummy plan `{SQLT_INT, sizeof(int64_t), 0, SQLCS_IMPLICIT}`; else push `ChooseScanDefinePlan(...)` per active column.
     - Resize `state->defines.assign(state->define_plans.size(), nullptr);`, allocate `slots[0]` (`state->AllocateBufferSlot(0)`), and define `slots[0]` (`state->BindSlotDefines(0)`).
     - Record `OracleDebugRecordScanBufferBytes` summing all byte buffers plus `datetime_arrays[i].Size() * sizeof(OCIDateTime *)` in `slots[0]`.
   - **`OracleQueryFunction`**:
     - Pick active buffer index `idx_t current_slot_idx = 0;`:
       - **First call (`!gstate.executed`)**:
         - Record `OracleDebugRecordQuery(sql_to_execute)`, execute directly with `iters = static_cast<ub4>(gstate.fetch_size)`:
           `status = OCIStmtExecute(ctx->svchp, gstate.stmt.get(), ctx->errhp, static_cast<ub4>(gstate.fetch_size), 0, nullptr, nullptr, OCI_DEFAULT);`
         - If `status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO && status != OCI_NO_DATA`, call `CheckOCIError(status, ctx->errhp, "Failed to execute OCI statement")`.
         - Read `OCI_ATTR_ROWS_FETCHED` into `slots[0].rows_fetched`, set `slots[0].fetch_status = status`, `slots[0].truncation_ora1406 = (status == OCI_SUCCESS_WITH_INFO && OCIErrorCodeMatches(ctx->errhp, 1406))`, `gstate.executed = true`.
         - If `status != OCI_NO_DATA && slots[0].rows_fetched == gstate.fetch_size`, `gstate.full_batches = 1`.
       - **Subsequent calls when `gstate.prefetch_pending`**:
         - Call `gstate.WaitForPrefetch()` (which waits for `!prefetch_in_flight` under `prefetch_mutex` and clears `gstate.prefetch_pending = false`), set `current_slot_idx = gstate.prefetch_target_slot`.
         - If `slots[current_slot_idx].has_error`, throw `IOException("%s", slots[current_slot_idx].error_message.c_str())`.
       - **Subsequent calls when `!gstate.prefetch_pending` (Batch 2 before async activates)**:
         - Run synchronous `OCIStmtFetch2` into `slots[0]`, check error, read `OCI_ATTR_ROWS_FETCHED`, set `truncation_ora1406`.
         - If `status != OCI_NO_DATA && slots[0].rows_fetched == gstate.fetch_size`, increment `gstate.full_batches`.
     - Record `OracleDebugRecordFetch(slot.rows_fetched)` on the main thread for EVERY batch (preserving `streaming.test` `fetch_calls >= 4` and `max_rows_per_fetch <= 3`).
     - Validate truncation BEFORE checking `ORA-01406`: for each active column `active_idx`, compute `sb2 ind_mask = 0; for (idx_t r = 0; r < rows_fetched; r++) { ind_mask |= inds[r]; }`, store `col_all_valid[active_idx] = (ind_mask == 0);`, and only when `ind_mask != 0` scan for `ind == -2 || ind > 0` throwing `IOException("Oracle value for column \"%s\" exceeds the bounded fetch buffer", col_name.c_str())`. Then check `slot.truncation_ora1406` throwing the existing `ORA-01406` message.
     - If `slot.fetch_status == OCI_NO_DATA && slot.rows_fetched == 0`: mark `gstate.finished = true; output.SetChildCardinality(0); return;`.
     - Decode any `OCIDateTime` output columns (`plan.datetime_dtype != 0`) from `slots[current_slot_idx]` BEFORE launching background prefetch so `OCIDateTimeGetDate`/`GetTime`/`GetTimeZoneOffset` never access `ctx->authp` (`OCISession*`) concurrently while the worker executes `OCIStmtFetch2` on `ctx->svchp`.
     - If `slot.fetch_status != OCI_NO_DATA && gstate.full_batches >= 2`: compute `idx_t next_slot_idx = 1 - current_slot_idx;`, allocate `slots[next_slot_idx]` if needed, call `gstate.BindSlotDefines(next_slot_idx)`, and launch `gstate.StartPrefetchForSlot(next_slot_idx)` BEFORE decoding the remaining non-datetime columns from `slots[current_slot_idx]` so SQL*Net I/O runs concurrently with numeric/decimal/string/vector decoding and downstream DuckDB operators.
     - Decode each remaining output column (`plan.datetime_dtype == 0`) from `slots[current_slot_idx]` by constructing `OracleColumnBatch` (passing `all_valid = col_all_valid[active_idx]`, `define_type = plan.define_type`, `session = ctx->authp`, `errhp = ctx->errhp`) and calling `PopulateOracleOutputColumn(context, output_vector, batch)`.
     - Call `output.SetChildCardinality(slot.rows_fetched);`, and if `slot.fetch_status == OCI_NO_DATA`, set `gstate.finished = true;`.
3. **`src/include/oracle_type_conversion.hpp` and `src/oracle_type_conversion.cpp`**:
   - Once `OracleQueryFunction` calls `PopulateOracleOutputColumn(context, output_vector, batch)` directly, remove the transitional 10-argument `PopulateOracleOutputColumn` forwarding overload from both files and delete the now-unused `IndicatorsAllValid` helper from `src/oracle_type_conversion.cpp` (`CPP-05`).

## Edge Cases & Error Semantics

- **Zero-overhead short queries (`< 2` full batches)**: Point lookups and single-batch scans allocate only `slots[0]`, never allocate `worker_err`, never call `OCIDefineByPos` a second time, and never spawn `prefetch_thread`.
- **Early cancellation / `LIMIT` teardown**: When DuckDB stops pulling chunks while a background prefetch is in flight, `~OracleScanState()` joins `prefetch_thread` first inside `StopPrefetchThread()` before `stmt` (`OCIStmtRelease`), `slots` (`OCIArrayDescriptorFree`), `worker_err` (`OCIHandleFree`), and `conn_handle` destroy in reverse order.
- **No concurrent `OCIStmt`, `OCISession`, or `OCIError` sharing**: Main thread branches on `prefetch_pending`, accesses `prefetch_in_flight` strictly under `prefetch_mutex`, and decodes `OCIDateTime` columns plus rebinds `defines` strictly when `!prefetch_pending`; worker thread touches only `stmt`, `worker_err`, and `slots[prefetch_target_slot]`, while main thread reads only non-datetime buffers in `slots[current_slot_idx]` and uses `ctx->errhp`.
- **`streaming.test` invariants**: With `oracle_array_size = 3` and 10 rows, Batch 1 executes `OCIStmtExecute(iters = 3)` (3 rows) and Batch 2 fetches synchronously (3 rows, triggering async prefetch of Batch 3). Batch 3 returns 3 rows (prefetching Batch 4) and Batch 4 returns 1 row (`OCI_NO_DATA`), recording `fetch_calls == 4 >= 4`, `max_rows_per_fetch == 3 <= 3`, and `scan_buffer_bytes > 0`.
- **Re-check `OCIStmtExecute` on empty table**: Returns `OCI_NO_DATA` with `rows_fetched == 0`, records `OracleDebugRecordFetch(0)`, sets `finished = true`, and emits cardinality `0` without launching any thread.
- **Definition order**: Define `OracleScanState` methods in `src/oracle_scan.cpp` matching declaration order in `src/include/oracle_table_function.hpp` per `cpp-code`.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline query & tuning tests | `./build/release/test/unittest "test/unit_tests/test_query_function.test"` and `make test-unit` | All unit tests pass without Instant Client installed |
| Live binary scan, streaming & early teardown | `make integration` (including `streaming.test`, `type_conversion.test`, `type_registry.test`, and `TZ=America/New_York` check) | Exact binary values across all types, `streaming.test` bounds green, zero crashes or leaks on sustained and truncated scans |

## Verification

```bash
clang-format --dry-run --Werror src/include/oracle_table_function.hpp src/oracle_scan.cpp src/include/oracle_type_conversion.hpp src/oracle_type_conversion.cpp
make release
make lint
./build/release/test/unittest "test/unit_tests/test_query_function.test"
make test-unit
```

## Acceptance Criteria

- [ ] Maps to R5: `OracleInitGlobal` defines `BIGINT` (`SQLT_INT`), `FLOAT` (`SQLT_BFLOAT`), `DOUBLE` (`SQLT_BDOUBLE`), `DATE` (`SQLT_DAT`), `DECIMAL` (`SQLT_NUM`), `TIMESTAMP`/`TZ`/`LTZ` (`OCIDateTimeArray`), `BLOB` (`SQLT_BIN`), and text/JSON/VECTOR/GEOMETRY/`oracle_number_as = 'VARCHAR'` (`SQLT_CHR` + `SQLCS_NCHAR`).
- [ ] Initial batch runs via `OCIStmtExecute(..., iters = fetch_size)` and records `OracleDebugRecordFetch(rows_fetched)`.
- [ ] Double-buffered async prefetch activates only after `full_batches >= 2`, uses a dedicated `OCIHandlePtr<OCIError> worker_err`, separates main-thread `prefetch_pending` from mutex-guarded `prefetch_in_flight`, reuses preserved `OCIDefine*` handles across `slots[2]`, resets per-buffer status fields and catches all worker errors cleanly, and joins `prefetch_thread` first in `~OracleScanState()` before `stmt`, `slots`, `worker_err`, and `conn_handle` destroy.
- [ ] Transitional 10-argument `PopulateOracleOutputColumn` wrapper, unused `IndicatorsAllValid`, and unused `OracleScanState(idx_t column_count)` parameter are retired.
- [ ] Branchless OR-reduction indicator checks run before `ORA-01406` checks and pass `all_valid` into `PopulateOracleOutputColumn`, preserving `output.SetChildCardinality(rows_fetched)`.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- Oracle's OCI Programmer's Guide explicitly supports passing a previously allocated non-null `*defnpp` to `OCIDefineByPos` between `OCIStmtFetch2` calls to redirect output buffers without reallocating define handles.
- Captured `slot.truncation_ora1406` immediately after `OCIStmtExecute`/`OCIStmtFetch2` before `OCIAttrGet(..., OCI_ATTR_ROWS_FETCHED)` so `errhp` cannot be overwritten prior to checking `ORA-01406`, while still throwing per-column indicator truncation errors before `slot.truncation_ora1406`.
- Verified offline via `CCACHE_DISABLE=1 make release`, `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp`, `CCACHE_DISABLE=1 make tidy-check`, `./build/release/test/unittest "test/unit_tests/test_query_function.test"`, and `make test-unit`. `make lint` could not download `black==24.*` into `format_venv` inside the offline sandbox, and live containerized `make integration` remains to be run at end-of-chapter verification.
