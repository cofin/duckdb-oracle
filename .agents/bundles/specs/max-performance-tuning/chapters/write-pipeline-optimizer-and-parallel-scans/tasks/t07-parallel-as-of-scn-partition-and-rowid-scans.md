---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t07"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Implement snapshot-consistent AS OF SCN parallel partition and ROWID-range scans via OracleScanLocalState and dynamic MaxThreads"
description: "Extract OracleScanStreamState for single and parallel scan streams, implement OracleInitLocal and dynamic OracleScanState::MaxThreads(), plan shared AS OF SCN PARTITION and USER_EXTENTS/DBA_EXTENTS ROWID-range splits with silent single-thread fallback, and run work-stealing parallel execution in OracleQueryFunction."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "write-pipeline-optimizer-and-parallel-scans:t04"
read_set:
  - "src/include/oracle_table_function.hpp:40-97"
  - "src/oracle_scan.cpp:453-759"
  - "src/include/oracle_catalog_state.hpp:26-96"
  - "duckdb/src/include/duckdb/function/table_function.hpp:74-112"
  - "duckdb/src/include/duckdb/function/table_function.hpp:354-360"
files:
  - src/include/oracle_table_function.hpp
  - src/oracle_scan.cpp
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
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleScanState
    title: "Scan global state and local state definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan initialization and fetch execution loop"
  - id: catalog-hdr
    resource: repo:src/include/oracle_catalog_state.hpp::OracleCatalogState
    title: "Catalog partition metadata and session-user helpers"
  - id: duckdb-tf
    resource: repo:duckdb/src/include/duckdb/function/table_function.hpp::LocalTableFunctionState
    title: "DuckDB v2.0.1 parallel table scan global/local state contract"
tags: [oracle, scan, parallel, flashback-scn, rowid, partition]
completed_at: 2026-12-11T17:10:43Z
---

# Implement snapshot-consistent AS OF SCN parallel partition and ROWID-range scans via OracleScanLocalState and dynamic MaxThreads

## Objective & Scope Boundary

Enable snapshot-consistent parallel scanning (`MaxThreads() > 1`) for large Oracle base tables in `src/include/oracle_table_function.hpp` and `src/oracle_scan.cpp`. Extract per-cursor OCI resources into `OracleScanStreamState`, add `OracleScanLocalState` and `OracleInitLocal`, compute parallel `PARTITION ("P")` or `USER_EXTENTS`/`DBA_EXTENTS` `ROWID BETWEEN CHARTOROWID(...) AND CHARTOROWID(...)` splits anchored to one shared `CURRENT_SCN` (`AS OF SCN <scn>`), and fall back silently to `MaxThreads() = 1` whenever privileges are absent or fewer than two splits exist[^table-func-hdr][^oracle-scan][^catalog-hdr][^duckdb-tf].

Out of scope: registering `OracleInitLocal` on `TableFunction` in `src/storage/oracle_table_entry.cpp` and `src/oracle_functions.cpp` (owned by `t09`).

## Bounded Read Manifest

- `"src/include/oracle_table_function.hpp:40-97"`
- `"src/oracle_scan.cpp:453-759"`
- `"src/include/oracle_catalog_state.hpp:26-96"`
- `"duckdb/src/include/duckdb/function/table_function.hpp:74-112"`
- `"duckdb/src/include/duckdb/function/table_function.hpp:354-360"`

## Symbol & Signature Contracts

1. In `src/include/oracle_table_function.hpp`:
   - Include `<atomic>`.
   - Define `OracleParallelSplit`:
     ```cpp
     struct OracleParallelSplit {
         string from_sql;
         string extra_where;
     };
     ```
   - Define `struct OracleScanStreamState` encapsulating one OCI cursor's complete runtime state (all binary/text define buffers, `OCIDateTimeArray`s, indicators, `return_lens`, `defines`, double-buffer async prefetch state from Chapter 1, `conn_handle`, `worker_errhp`, `stmt`, `executed_query`, `fetch_size`, `executed`, `finished`, `full_batches`). Strictly preserve RAII member order: `conn_handle` first, then `worker_errhp`, then define buffer arrays / `OCIDateTimeArray`s, then `stmt`, then async thread state (joined first in `~OracleScanStreamState()`).
   - Update `OracleScanState : public GlobalTableFunctionState`:
     - Holds shared read-only column layout (`column_mapping`, `active_bind_cols`, `output_to_active_idx`, `active_col_names`, `active_oracle_types`, `dynamic_where_clauses`, `fetch_size`, `prefetch_rows`, `fallback_filter_expr`).
     - Holds single-stream state `unique_ptr<OracleScanStreamState> single_stream;` (non-null ONLY when `max_threads == 1`) plus fallback `ExpressionExecutor` / `SelectionVector` for single-stream mode.
     - Holds parallel coordination state:
       - `vector<OracleParallelSplit> parallel_splits;`
       - `std::atomic<idx_t> next_split_idx {0};`
       - `idx_t max_threads = 1;`
     - `bool IsParallel() const noexcept { return max_threads > 1 && !parallel_splits.empty(); }`
     - `idx_t MaxThreads() const override { return max_threads; }`
   - Define `struct OracleScanLocalState : public LocalTableFunctionState`:
     - `unique_ptr<OracleScanStreamState> stream;`
     - `unique_ptr<Expression> fallback_filter_expr;` (declared before `fallback_filter_executor` so the expression outlives its executor)
     - `unique_ptr<ExpressionExecutor> fallback_filter_executor;`
     - `SelectionVector fallback_filter_sel;`
   - Declare:
     ```cpp
     unique_ptr<LocalTableFunctionState> OracleInitLocal(ExecutionContext &context, TableFunctionInitInput &input,
                                                         GlobalTableFunctionState *global_state);
     ```
2. In `src/oracle_scan.cpp`:
   - Include `"oracle_connection.hpp"` (for scoped planning metadata queries) and `"oracle_catalog_state.hpp"`.
   - **Shared Stream Setup & Fetch Helpers** (inside anonymous `namespace { ... }`):
     - `PrepareScanStream(OracleScanStreamState &stream, const OracleBindData &bind, const OracleScanState &gstate, const string &sql, bool reuse_existing_connection)`:
       - Stop any prior async prefetch thread (`StopPrefetchThread()`), release any prior `stream.stmt`, and clear `stream.defines.assign(stream.define_plans.size(), nullptr)` so stale `OCIDefine*` handles are never reused across statements. Reset `executed = false`, `finished = false`, `full_batches = 0`, `prefetch_stop = false`, `prefetch_worker_started = false`, `prefetch_pending = false`, `prefetch_in_flight = false`, and both `slots[0..1]` status and error fields before preparing the next split.
       - Acquires `stream.conn_handle` only if `!reuse_existing_connection || !stream.conn_handle` (allowing a parallel worker to reuse its checked-out connection across consecutive splits without extra pool checkouts).
       - Prepares `stream.stmt` (`OCIStmtPtr`) via `PrepareOCIStatement`, applies `OCI_ATTR_CALL_TIMEOUT`, `OCI_ATTR_PREFETCH_ROWS`, `OCI_ATTR_PREFETCH_MEMORY`, and defines all active columns using Chapter 1's native binary defines (`SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM`/`OCIDateTimeArray`/`SQLT_CHR`/`SQLT_BIN`).
     - `FetchNextChunkFromStream(ClientContext &context, const OracleBindData &bind, const OracleScanState &gstate, OracleScanStreamState &stream, DataChunk &output)`: runs Chapter 1's `OCIStmtExecute(iters = fetch_size)` + `OracleDebugRecordFetch` + double-buffered async prefetch + `PopulateOracleOutputColumn` + `output.SetChildCardinality(rows_fetched)`.
   - **Parallel Split Planning (`TryPlanParallelSplits`)** called in `OracleInitGlobal`:
     - Eligibility check (zero RTTs):
       - `bind.is_base_table`
       - `bind.estimated_rows.IsValid() && bind.estimated_rows.GetIndex() >= 100000`
       - `OracleEffectiveConnectionLimit(bind.settings) >= 2`
       - `!bind.direct_from_sql.empty() && bind.direct_from_sql.find(" AS OF ") == string::npos`
       - `!bind.pushed_limit.IsValid() && !bind.pushed_offset.IsValid() && bind.pushed_order_by.empty() && !bind.has_pushed_aggregate && !bind.pushed_distinct`
       - `!HasDuplicateColumnNames(bind.original_names) && !bind.schema_name.empty() && !bind.table_name.empty()`
     - Cap workers: `const idx_t max_workers = MinValue<idx_t>(OracleEffectiveConnectionLimit(bind.settings), 8);`
     - Wrap the entire split discovery in `try { ... } catch (...) { return {}; }` so any missing privilege or metadata failure falls back silently to `MaxThreads() = 1`.
     - Step 1 (Partitions): if `bind.catalog_state`, call `auto part_meta = bind.catalog_state->LoadPartitionMetadata(bind.schema_name, bind.table_name);` BEFORE opening `plan_conn` (zero nested checkouts).
     - Step 2 (Shared SCN on scoped `OracleConnection plan_conn`):
       - Try `SELECT CURRENT_SCN FROM V$DATABASE`; on error catch and fall back to `SELECT DBMS_FLASHBACK.GET_SYSTEM_CHANGE_NUMBER FROM DUAL`.
       - Validate positive integer `scn_str`; if empty/invalid, return `{}`.
     - Step 3a (Partition splits): if `part_meta.is_partitioned && part_meta.partition_names.size() >= 2`:
       - Verify partition metadata was not truncated by `WHERE ROWNUM <= metadata_result_limit`: if `part_meta.partition_names.size() >= OracleEffectiveMetadataResultLimit(bind.catalog_state->settings)`, fall back to `MaxThreads() = 1` (return `{}`) so trailing partitions are never dropped.
       - Build one `OracleParallelSplit` per partition: `from_sql = StringUtil::Format("%s.%s PARTITION (%s) AS OF SCN %s", quoted_schema, quoted_table, KeywordHelper::WriteQuotedAndEscaped(part_name, '"'), scn_str)`, `extra_where = ""`.
       - Return splits (`plan_conn` closes on scope exit before `OracleInitGlobal` returns).
     - Step 3b (`ROWID`-range splits on the SAME `plan_conn`):
       - Query `(data_object_id, relative_fno, block_id, blocks)` from `user_extents e JOIN user_objects o` when `bind.owner_is_session_user` (else `dba_extents e JOIN all_objects o`), filtering `e.segment_type = 'TABLE' AND o.object_type = 'TABLE' AND o.subobject_name IS NULL AND o.data_object_id IS NOT NULL ORDER BY e.relative_fno, e.block_id`.
       - Compute `total_blocks` across all returned extents; if `total_blocks < 2` or multiple distinct `data_object_id` values exist, return `{}`.
       - Coalesce contiguous extents sharing `(data_object_id, relative_fno)` where `block_id == prev_end_block`, then subdivide large runs and group sorted extents into `<= 16` (`target_chunks = MinValue<idx_t>(MinValue<idx_t>(max_workers * 2, total_blocks), 16)`) non-overlapping `(data_object_id, lo_rfno, lo_block, hi_rfno, hi_block)` ranges. Each range spans from its first extent's `(lo_rfno, lo_block)` to its last extent's `(hi_rfno, hi_block)` in sorted `(relative_fno, block_id)` order, covering 100% of extents with zero dropped runs (return `{}` if `< 2` ranges result).
       - Convert all `(lo_rfno, lo_block, hi_rfno, hi_block)` ranges to exact extended ROWID strings in ONE `UNION ALL` query on `plan_conn` using `DBMS_ROWID.ROWID_CREATE(1, obj_id, lo_rfno, lo_blk, 0)` and `DBMS_ROWID.ROWID_CREATE(1, obj_id, hi_rfno, hi_blk, 32767)`.
       - Build one `OracleParallelSplit` per range: `from_sql = StringUtil::Format("%s.%s AS OF SCN %s", quoted_schema, quoted_table, scn_str)`, `extra_where = StringUtil::Format("ROWID BETWEEN CHARTOROWID('%s') AND CHARTOROWID('%s')", lo_rid, hi_rid)`.
       - Return splits (`plan_conn` closes cleanly before `OracleInitGlobal` returns).
   - **Global / Local State Execution (`OracleInitGlobal`, `OracleInitLocal`, `OracleQueryFunction`)**:
     - In `OracleInitGlobal`: if `TryPlanParallelSplits` returns `>= 2` splits, store `state->parallel_splits`, set `state->max_threads = MinValue<idx_t>(max_workers, state->parallel_splits.size())`, and leave `state->single_stream = nullptr` (holding ZERO pooled connections globally). Otherwise keep `state->max_threads = 1` and initialize `state->single_stream` normally.
     - In `OracleInitLocal`: allocate `OracleScanLocalState`; if `gstate.IsParallel()` and `gstate.fallback_filter_expr`, clone `lstate->fallback_filter_expr = gstate.fallback_filter_expr->Copy();`, initialize `lstate->fallback_filter_executor = make_uniq<ExpressionExecutor>(context.client, *lstate->fallback_filter_expr);`, and initialize `lstate->fallback_filter_sel.Initialize(STANDARD_VECTOR_SIZE)` (keeping `unique_ptr<Expression> fallback_filter_expr;` on `OracleScanLocalState` above `fallback_filter_executor` so the expression outlives its executor).
     - In `OracleQueryFunction`:
       - Single-threaded branch (`!gstate.IsParallel()`): fetch from `*gstate.single_stream` (unchanged behavior + fallback static filter loop).
       - Parallel branch (`gstate.IsParallel()`): loop claiming splits via `gstate.next_split_idx.fetch_add(1, std::memory_order_acq_rel)`:
         - When a worker has no active stream or its stream reached `finished == true`, claim `split_idx`.
         - If `split_idx >= gstate.parallel_splits.size()`: destroy `lstate.stream` immediately (releasing its pooled connection back to the pool right away), set `output.SetChildCardinality(0)`, and return.
         - Assemble `split_where = gstate.dynamic_where_clauses` + optional `split.extra_where`, build `split_sql = BuildOracleScanQuery(bind, gstate.active_bind_cols, split_where, split.from_sql)`, and call `PrepareScanStream(*lstate.stream, bind, gstate, split_sql, /*reuse_existing_connection=*/true)`.
         - Fetch next chunk via `FetchNextChunkFromStream`; apply `lstate.fallback_filter_executor` if present (`output.Slice(lstate.fallback_filter_sel, selected_count)` when `selected_count > 0`); if `output.size() == 0`, call `output.Reset()` and continue looping to the next batch/split so empty splits never prematurely stop a worker or leak stale validity bits; otherwise return `output`.

## Edge Cases & Error Semantics

- **Zero connection-pool deadlock at `oracle_connection_limit = 2`**: `plan_conn` is closed before `OracleInitGlobal` returns and `single_stream` is `nullptr` in parallel mode, so both pooled connections are exclusively available to the two parallel workers.
- **Unprivileged accounts (no `V$DATABASE`, no `DBMS_FLASHBACK`, or no `DBA_EXTENTS`)**: `TryPlanParallelSplits` catches all OCI/SQL exceptions silently and returns `{}` -> `MaxThreads() == 1` with zero user-visible errors.
- **Index-organized tables (`IOT`), views, small tables (`< 100000` rows), single-partition tables, or scans with `LIMIT`/`TopN`/`Aggregate`/`DISTINCT`**: fail eligibility or yield `< 2` splits -> single-threaded execution (`MaxThreads() == 1`).
- **Mid-scan cancellation or exception in one parallel worker**: DuckDB destroys every `OracleScanLocalState`, joining every worker's async prefetch thread before releasing `OCIStmt`, freeing `OCIDateTimeArray`s, freeing `worker_errhp`, and returning `conn_handle` to the pool (zero-RTT read release).
- **Snapshot consistency**: every parallel split carries the exact same `AS OF SCN <scn>`, preventing duplicate or missing rows even if concurrent DML updates the Oracle table during the scan.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean compile, `clang-format` and `clang-tidy` exit `0` |
| Offline unit suite | `make test-unit` | All unit tests pass without Instant Client installed |
| Partitioned & multi-extent 100k+ row scans | Large base table with `DBMS_STATS` `num_rows >= 100000` and `oracle_connection_limit >= 2` | Exact row-count and checksum parity vs `oracle_connection_limit = 1` (live in Chapter 3) |
| Unprivileged fallback | User lacking `V$DATABASE`/`DBA_EXTENTS` | Silently runs with `MaxThreads() = 1` and returns exact rows (live in Chapter 3) |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_table_function.hpp src/oracle_scan.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] `OracleScanStreamState`, `OracleScanLocalState`, `OracleInitLocal`, and dynamic `OracleScanState::MaxThreads()` are cleanly structured with strict RAII teardown order.
- [ ] `TryPlanParallelSplits` enforces all eligibility guards (`is_base_table`, `estimated_rows >= 100000`, `connection_limit >= 2`, no pushed `LIMIT`/`OFFSET`/`TopN`/`Aggregate`/`DISTINCT`, no existing `AS OF`), releases its planning connection before returning, uses one shared `CURRENT_SCN`, supports `PARTITION ("P")` and `USER_EXTENTS`/`DBA_EXTENTS` + `DBMS_ROWID.ROWID_CREATE` splits, and falls back silently to `MaxThreads() = 1` on any failure.
- [ ] Parallel workers reuse their pooled connection across consecutive splits and release it immediately when splits are exhausted.
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Extracted `OracleScanStreamState` with strict bottom-to-top RAII destruction order (`prefetch_thread` joined in `~OracleScanStreamState()` -> `stmt` -> `slots` -> `worker_err` -> `conn_handle`) and added `OracleParallelSplit`, `OracleScanLocalState`, `OracleInitLocal`, and dynamic `OracleScanState::MaxThreads()`.
- Wrapped `DBMS_ROWID.ROWID_CREATE(1, ...)` calls in `ROWIDTOCHAR(...)` inside the single `UNION ALL` conversion query so `OracleConnection::Query` receives canonical 18-char `VARCHAR2` strings cleanly without `SQLT_RDD` buffer-sizing ambiguity, and validated characters against `[A-Za-z0-9+/]` before building `CHARTOROWID(...)` predicates.
- Guarded single-partition tables (`part_meta.is_partitioned && part_meta.partition_names.size() < 2`) to return `{}` immediately before issuing extent queries, and preserved `if (!data.local_state)` defensive check in `OracleQueryFunction` until `t09` wires `OracleInitLocal` onto `TableFunction`.
- Verification caveats:
  - Live Oracle 23ai partitioned / multi-extent parallel scan and unprivileged fallback integration tests are deferred to Chapter 3 after `t09` registers `OracleInitLocal` and sets `OracleBindData::is_base_table`.
  - `make format-check` could not install `black==24.*` inside the offline sandbox; verified formatting and static analysis directly via `clang-format --dry-run --Werror src/include/oracle_table_function.hpp src/oracle_scan.cpp && make tidy-check` (0 warnings across all 16 files), `make release`, and `make test-unit` (17/17 passed). Also observed an unrelated formatting violation in undeclared file `src/oracle_optimizer.cpp:565` (left untouched per ownership rules).
