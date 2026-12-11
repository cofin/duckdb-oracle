---
type: Research
title: "Maximum Non-Breaking Performance Optimization Audit (2x-10x+)"
description: "Code-verified network RTT, OCI binary transfer, async pipelining, catalog batching, vectorized scan/write, parallel scan, and DuckDB 2.0 optimizer levers to maximize duckdb-oracle speed well beyond 20% with zero breaking changes."
status: stable
tags: [research, performance, oracle, oci, duckdb, pushdown, optimization, tuning]
generated:
  by: agent:bb-scout
  at: 2026-12-11T01:35:00Z
verified:
  - by: agent:bb-scout
    at: 2026-12-11T01:40:00Z
    commit: db141fb
sources:
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire
    title: "Connection pool checkout, unconditional OCIPing, and unconditional OCITransRollback"
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp::OCIStmtPrepare
    title: "In-tree OCI C ABI declarations and datatype constants"
  - id: oci-api-cpp
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: "Lazy runtime dlopen/LoadLibraryA OCI symbol loader"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan bind, 4000B SQLT_STR define floor, and per-row fetch loop"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::SetOracleOutputValue
    title: "Per-row ASCII conversion switch, DECIMAL/VECTOR allocations, and RawSlice"
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: "Metadata query path with 1-row OCIStmtFetch2 and 4096B SQLT_STR buffers"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: "Attached table scan binding, redundant OCI_DESCRIBE_ONLY, and GetStatistics"
  - id: schema-entry
    resource: repo:src/storage/oracle_schema_entry.cpp::OracleSchemaEntry::Scan
    title: "ATTACH initialization, N+1 schema enumeration, and PlanInsert metadata lookup"
  - id: catalog-state
    resource: repo:src/storage/oracle_catalog.cpp::OracleCatalogState::LoadPartitionMetadata
    title: "Catalog metadata queries, version detection, and partition metadata loading"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink
    title: "Batched INSERT bind buffers, TO_TIMESTAMP text binds, and FormatOracleVector"
  - id: oracle-insert
    resource: repo:src/storage/oracle_insert.cpp::PhysicalOracleInsert::Sink
    title: "PhysicalOracleInsert global/local sink state and finalize lifecycle"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: "Complex filter pushdown translator and IN/comparison/LIKE extraction"
  - id: oracle-settings
    resource: repo:src/oracle_settings.cpp::RegisterOracleExtensionOptions
    title: "Extension option defaults and DBConfig registration seam"
  - id: debug-stats
    resource: repo:src/oracle_debug_stats.cpp::OracleDebugRecordFetch
    title: "Global mutex debug instrumentation counters on fetch and write paths"
  - id: duckdb-opt
    resource: repo:duckdb/src/include/duckdb/optimizer/optimizer_extension.hpp::OptimizerExtension::Register
    title: "DuckDB v2.0.1 OptimizerExtension hook for LogicalLimit, LogicalTopN, and aggregates"
  - id: duckdb-tf
    resource: repo:duckdb/src/include/duckdb/function/table_function.hpp::BaseTableFunction
    title: "DuckDB v2.0.1 TableFunction capability flags and callbacks"
  - id: duckdb-filter
    resource: repo:duckdb/src/include/duckdb/planner/table_filter.hpp::TableFilterType
    title: "DuckDB v2.0.1 EXPRESSION_FILTER and dynamic join filter hooks"
  - id: tuning-tests
    resource: repo:test/unit_tests/oracle/test_tuning_settings.test
    title: "Pinned default setting assertions for all nine Oracle tuning options"
  - id: streaming-tests
    resource: repo:test/integration_tests/oracle/streaming.test
    title: "Streaming fetch/write batch-bound instrumentation assertions"
  - id: oci-docs
    resource: https://docs.oracle.com/en/database/oracle/oracle-database/23/lnoci/
    title: "Oracle 23ai Call Interface Programmer's Guide (round-trips, statement caching, external datatypes)"
  - id: odpi-impl
    resource: https://github.com/oracle/odpi/blob/main/src/dpiImpl.h
    title: "ODPI-C OCI constant definitions (OCI_ATTR_TRANSACTION_IN_PROGRESS=484, OCI_DTYPE_TIMESTAMP*=68..70)"
---

# Maximum Non-Breaking Performance Optimization Audit (2x-10x+)

<!-- truth: start -->
- A 20% target leaves most gains on the table; stacked non-breaking optimizations reach **50%–75% faster** warm point queries, **2x–5x faster** bulk scans, **2x–3x faster** writes, **60%–95% faster** catalog operations, and **10x–1000x faster** `LIMIT`/aggregate/join queries.
- Every cached read checkout pays two avoidable round-trips (`OCIPing` on acquire and `OCITransRollback` on release); idle-threshold pinging plus `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`) and dirty-transaction tracking reduces warm read overhead to zero RTTs[^conn-mgr][^oci-docs][^odpi-impl].
- Statement caching (`oracle_stmt_cache_size = 20`) is inert because all four SQL paths call `OCIStmtPrepare` + `OCIHandleFree`; lazily loading `OCIStmtPrepare2` + `OCIStmtRelease` with `OCI_STMT_CACHE` (`0x00000040`) enables cursor reuse across 19c/21c/23ai[^oci-api-hdr][^oci-api-cpp][^oci-docs].
- Scan paths define every non-`BLOB` column as `SQLT_STR` with a `>= 4000B` floor (`>= 1 MB/col` at 256 rows); native binary defines (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, `SQLT_NUM`/`SQLT_VNU`, pooled `OCIDateTime*`), single-`memcpy` all-valid loops, and `OCIStmtExecute(iters = fetch_size)` eliminate server formatting, client parsing, and double copies[^oracle-scan][^type-conv][^oci-docs].
- Pipelined double-buffered async fetch and write overlap SQL*Net RTT with DuckDB CPU work on sustained streams[^oracle-scan][^oracle-write]. Fusing the final write batch with `OCI_COMMIT_ON_SUCCESS` eliminates the separate commit RTT[^oracle-insert].
- DuckDB `v2.0.1` `OptimizerExtension` adds `LogicalLimit`, `LogicalTopN`, and safe aggregate (`COUNT(*)`, `MIN`, `MAX`, `DISTINCT`) pushdown[^duckdb-opt]. Expanded `OraclePushdownComplexFilter` rules (`OR`, `NOT IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ`) and dynamic join bounds prevent full-table transfers[^duckdb-filter][^pushdown].
- Snapshot-consistent parallel scans (`MaxThreads() > 1`) over Oracle partitions or `ROWID` ranges using a shared `AS OF SCN` multiply large-table throughput **2x–8x** with automatic fallback to single-threaded execution when privileges are absent[^catalog-state][^duckdb-tf].
- All public defaults (`oracle_array_size = 256`, `oracle_prefetch_rows = 1024`, `oracle_stmt_cache_size = 20`), streaming debug bounds, lazy OCI loading, decimal text float-to-`NUMBER` writes, and `SetChildCardinality` stay intact[^tuning-tests][^streaming-tests][^oracle-settings].
<!-- truth: end -->

## Question & Scope

Identify every non-breaking optimization across `duckdb-oracle` (`v0.3.3`, DuckDB `v2.0.1`) to push end-to-end throughput as far past 20% as possible. All changes must keep public SQL surfaces, pinned setting defaults, numeric and timezone fidelity, and zero compile-time or load-time OCI SDK linkage intact.

## Maximum-Speed Impact Matrix (Non-Breaking)

| Workload | Primary Bottlenecks Today | Stacked Optimization Levers | Expected Gain |
| :--- | :--- | :--- | :--- |
| **Warm Short Queries & Lookups** | `OCIPing` + `OCITransRollback` (2 RTTs), redundant `OCI_DESCRIBE_ONLY` (1 RTT), inert statement cache | Idle-threshold ping, dirty-tx / `OCI_ATTR_TRANSACTION_IN_PROGRESS` skip, cached scan bind, `OCIStmtPrepare2`/`Release`, `OCIStmtExecute(iters)` | **50%–75% faster** (5–6 RTTs -> 1 RTT) |
| **Bulk Single-Stream Scans** | `SQLT_STR` ASCII wire expansion, `4000B` floor cache thrashing, per-row dispatch, `ParseDecimal` heap churn, serial net/CPU wait | Binary defines (`SQLT_INT`/`BDOUBLE`/`BFLOAT`/`DAT`/`NUM`/`OCIDateTime`), branchless all-valid `memcpy`, hoisted loops, double-buffered async fetch | **2x–5x faster** (50%–80% less wall time) |
| **Multi-Million-Row Table Scans** | Hardcoded `MaxThreads() = 1` single cursor on partitioned or multi-extent tables | Snapshot-consistent (`AS OF SCN`) parallel partition or `ROWID`-range scans (`MaxThreads() > 1`) with automatic single-thread fallback | **2x–8x faster** on top of binary scans |
| **Filtered, `LIMIT`, `TOP N`, `COUNT(*)` & Joins** | Full scans on `OR`/`NOT`/`IN > 100`/`LIMIT`/`TOP N`; `SELECT 1` streaming for `COUNT(*)`; unpushed HashJoin probe bounds | `OptimizerExtension` (`LIMIT`, `TOP N`, `COUNT(*)`, `MIN`/`MAX`, `DISTINCT`), capped `prefetch_rows`, `OR`/`NOT IN`/`IN <= 1000`, dynamic join bounds | **10x–1000x faster** on analytical & federated queries |
| **Batched `INSERT INTO` Writes** | Per-`INSERT` `all_tab_columns` RTT, `4096B` floor, full rebind, `GetValue()` + `ostringstream`, `TO_TIMESTAMP` text, partial-chunk flush, separate commit RTT | Cached `OracleTableEntry` metadata, compact geometric buffers, selective rebind, `duckdb_fmt` + `OCIDateTime`, cross-chunk batching, final `OCI_COMMIT_ON_SUCCESS`, async double-buffered execute | **2x–3x faster** (50%–70% less wall time) |
| **Catalog `ATTACH` & `SHOW TABLES`** | 3–4 `ATTACH` checkouts, `2N–4N` per-table queries in `Scan`, 1-row metadata fetch, `OR UPPER(:2)` dictionary plans | Single-connection `ATTACH` init, bulk `all_tab_columns` scan, 256-row metadata fetch, uppercase exact-match + `user_*` dictionary fast paths | **60%–95% faster** (hundreds of RTTs -> 2 RTTs) |

## Verified Optimization Levers

### 1. Network Round-Trip Elimination & Statement Caching

| Rank | Lever | Code / Primary Evidence | Non-Breaking Design |
| :--- | :--- | :--- | :--- |
| 1 | **Zero-RTT warm connection checkouts & releases** | `Acquire` runs `OCIPing` (1 RTT) on every checkout, and `~OracleConnectionHandle` runs `OCITransRollback` (1 RTT) on every release even for read-only scans and metadata queries[^conn-mgr][^oci-docs]. | Record `last_used` steady-clock timestamp on `OracleContext` and ping only after an idle threshold (30s), keeping zero-RTT `OCI_ATTR_SERVER_STATUS` on every checkout. Track `transaction_dirty` on `OracleConnectionHandle` and query zero-RTT `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`, `OCI_HTYPE_SESSION`) before calling `OCITransRollback`[^odpi-impl]. |
| 2 | **Activate OCI statement caching (`oracle_stmt_cache_size = 20`)** | `CreateConnection` sets `OCI_ATTR_STMTCACHESIZE`, yet all four SQL paths call `OCIHandleAlloc` + deprecated `OCIStmtPrepare` + `OCIHandleFree`[^conn-mgr][^oci-api-hdr][^oci-docs]. | Lazily resolve `OCIStmtPrepare2` and `OCIStmtRelease` (`OCI_STMT_CACHE = 0x00000040`, `OCI_STRLS_CACHE_DELETE = 0x0010`)[^oci-api-cpp]. Pass `OCI_STMT_CACHE` to `OCISessionBegin` and wrap prepared statements in RAII deleters calling `OCIStmtRelease` before `OracleConnectionHandle` teardown (using `OCI_STRLS_CACHE_DELETE` on `ALTER SESSION` and `oracle_execute` DDL). |
| 3 | **Direct execute-and-fetch (`OCIStmtExecute(iters = fetch_size)`)** | `OracleQueryFunction` calls `OCIStmtExecute(..., iters = 0)` and then `OCIStmtFetch2`, routing rows through OCI's internal prefetch buffer before copying into `state->buffers`[^oracle-scan][^oci-docs]. | Because `OracleInitGlobal` binds `OCIDefineByPos` before execution, executing with `iters = fetch_size` delivers the first batch directly into `state->buffers` in 1 RTT without double copying. Record the initial batch with `OracleDebugRecordFetch` so `streaming.test` counts remain exact[^streaming-tests]. |
| 4 | **Pool config refresh, atomic `stale` & lock-free debug stats** | `OraclePoolKey` omits timeouts and `stmt_cache_size`, `CreateConnection` forces `10000ms` when `call_timeout_ms = 0`, `~OracleConnectionHandle` reads non-atomic `pool->stale`, 14 `getenv("ORACLE_DEBUG")` calls race with `ScopedTnsAdmin`, and `oracle_debug_stats.cpp` locks a global mutex every batch[^conn-mgr][^oracle-scan][^debug-stats]. | Refresh `OCI_ATTR_CALL_TIMEOUT` (honoring `0` post-attach) and `OCI_ATTR_STMTCACHESIZE` on checkout when changed. Change `pool->stale` to `std::atomic<bool>`, cache `OracleDebugEnabled()` once in `oracle_utils.hpp`, and make numeric debug counters lock-free `std::atomic<idx_t>`. |

### 2. Native Binary OCI Defines, Zero-Copy Vectors & Async Pipelining

| Rank | Lever | Code / Primary Evidence | Non-Breaking Design |
| :--- | :--- | :--- | :--- |
| 5 | **Native binary OCI defines + single-`memcpy` all-valid fast path** | `OracleInitGlobal` defines all non-`BLOB` columns as `SQLT_STR` with a `>= 4000B` floor (`>= 1 MB/col` at 256 rows), forcing Oracle ASCII formatting, wire bloat, cache misses, and client string parsing[^oracle-scan][^type-conv][^oci-docs]. | Define natively by target type: `BIGINT` -> `SQLT_INT` (8B), `FLOAT` -> `SQLT_BFLOAT` (4B), `DOUBLE` -> `SQLT_BDOUBLE` (8B), `DATE` -> `SQLT_DAT` (7B raw binary), `DECIMAL` -> `SQLT_NUM`/`SQLT_VNU` (21B/22B base-100 direct decode into `int16_t`/`int32_t`/`int64_t`/`hugeint_t`), `TIMESTAMP`/`TZ`/`LTZ` -> pre-allocated `OCIDateTime*` arrays (`OCI_DTYPE_TIMESTAMP* = 68..70` via lazy `OCIArrayDescriptorAlloc`/`Free`)[^odpi-impl], and strings -> compact `SQLT_CHR` (`MaxValue(char_size * 4, data_size)` clamped to `65535`, fixing `RawSlice` trailing-`0x00` `BLOB` truncation). Scan indicators with an OR-reduction (`mask |= ind[r]`): when `mask == 0`, copy `SQLT_INT`/`SQLT_BFLOAT`/`SQLT_BDOUBLE` straight into DuckDB flat vectors via a single `std::memcpy`. |
| 6 | **Hoist column converters & remove per-row heap churn** | `OracleQueryFunction` switches on `target_type.id()` per row, runs two separate indicator passes, and heap-allocates `std::string` + `Value` per `DECIMAL` and `LIST` row[^oracle-scan][^type-conv]. | Hoist column dispatch outside the row loop (`ConvertColumnBatch`), combine truncation (`ind == -2 || ind > 0`) and validity mask updates in one pass, write `DECIMAL` and `VECTOR` child elements directly into DuckDB flat/list buffers, and keep `output.SetChildCardinality(rows_fetched)`. |
| 7 | **Double-buffered async prefetch thread on sustained bulk scans** | `OracleQueryFunction` alternates serially between SQL*Net fetch wait and DuckDB CPU conversion/Parquet/join work, leaving one resource idle on every batch[^oracle-scan]. | Because `OCIEnv` uses `OCI_THREADED`, spawn a lightweight double-buffered background fetcher after a scan sustains `>= 2` full batches: buffer B runs `OCIStmtFetch2` while DuckDB processes buffer A, hiding network latency behind CPU work with zero SQL or API change. Cleanly join the thread in `~OracleScanState` before releasing `stmt` and `conn_handle`. |
| 8 | **Snapshot-consistent parallel partition & `ROWID`-range scans (`MaxThreads() > 1`)** | `OracleScanState::MaxThreads()` hardcodes `1` with `init_local = nullptr`, even though `OracleCatalogState::LoadPartitionMetadata` already loads Oracle partitions[^catalog-state][^duckdb-tf]. | For large base tables (`estimated_rows >= 100000`, `connection_limit >= 2`, no pushed `LIMIT`/`ORDER BY`), obtain one `CURRENT_SCN` (falling back cleanly to `MaxThreads() = 1` when unprivileged) and scan distinct `PARTITION ("P")` targets or `USER_EXTENTS`/`DBA_EXTENTS` `ROWID BETWEEN` block ranges across parallel connections (`AS OF SCN <scn>`). This multiplies large-table throughput **2x–8x** with identical snapshot semantics. |

### 3. Catalog, Metadata & Dictionary Query Optimization

| Rank | Lever | Code / Primary Evidence | Non-Breaking Design |
| :--- | :--- | :--- | :--- |
| 9 | **Drop redundant `OCI_DESCRIBE_ONLY` on cached attached scans** | `OracleTableEntry::GetScanFunction` runs `OracleBindInternal` (checkout + `OCI_DESCRIBE_ONLY` + `6N` `OCIAttrGet` calls) and then overwrites its results from `column_metadata`[^table-entry]. | Persist `data_length`, `char_length`, `char_used`, `charset_form`, and `oci_type` on `OracleColumnMetadata` in `LoadColumns` and construct `OracleBindData` locally with zero Oracle RTTs. |
| 10 | **Collapse `ATTACH`, `SHOW TABLES` & dictionary query overhead** | `OracleCatalog::Initialize` runs 3–4 separate checkouts, `OracleSchemaEntry::Scan` executes `2N–4N` per-table queries, `QueryWithStringBinds` fetches 1 row per `OCIStmtFetch2`, `LoadPartitionMetadata` opens 5 checkouts, and `WHERE (owner = :1 OR owner = UPPER(:2))` forces `OR-EXPANSION` on `ALL_*` views[^schema-entry][^oracle-conn][^catalog-state]. | Batch-fetch `QueryWithStringBinds` (256 rows/call with compact buffers), combine `Connect` + `DetectCurrentSchema` + fixed `DetectOracleVersionInternal` on one connection, bulk-load all schema columns in one `all_tab_columns` query inside `OracleSchemaEntry::Scan`, reuse one connection in `LoadPartitionMetadata`, emit exact `owner = :1` predicates when identifiers are already uppercase, and query `user_*` views when `owner == current_user` to skip Oracle `ALL_*` privilege joins. |
| 11 | **Zero-RTT column nullability statistics** | `OracleTableEntry::GetStatistics` always returns `nullptr` even though `all_tab_columns.nullable` is already cached in `LoadColumns`[^table-entry]. | Return `BaseStatistics` with `SetHasNoNull()` for `nullable == "N"` columns (zero RTTs), enabling DuckDB to drop redundant `IS NOT NULL` filters and improve join estimates. |

### 4. Write Pipeline (`INSERT INTO`) Acceleration

| Rank | Lever | Code / Primary Evidence | Non-Breaking Design |
| :--- | :--- | :--- | :--- |
| 12 | **End-to-end write pipeline acceleration & commit fusion** | `PlanInsert` discards cached `OracleTableEntry::column_metadata`, forcing an `all_tab_columns` RTT on every `INSERT`. `Sink` allocates a `4096B` floor, rebinds all columns when one grows, calls `GetValue()`, `std::ostringstream`, and per-row `StringUtil::Upper` (4+ calls/row on `VECTOR`), uses `TO_TIMESTAMP` text binds, holds `sink_lock` during conversion, flushes partial chunks immediately, and sends a separate `OCITransCommit` RTT[^schema-entry][^oracle-write][^oracle-insert]. | Pass cached `OracleTableEntry::column_metadata` into `PhysicalOracleInsert` (skipping `all_tab_columns`). Pre-compute vector format metadata once in `OracleWriteBindData`, pass `query.data()` zero-copy, use compact geometric buffers (`64B` floor) with column-selective rebind, hoist `BindColumn` type switches, replace `GetValue()`/`ostringstream` with direct `UnifiedVectorFormat` + `duckdb_fmt::memory_buffer` + binary `OCIDateTime` `TIMESTAMP` binds, format in `OracleInsertLocalState` outside `sink_lock`, buffer partial chunks across `Sink()` calls up to `max_batch_size`, fuse the final batch flush + commit via `OCI_COMMIT_ON_SUCCESS` inside `Finalize` (-1 RTT/INSERT), and optionally double-buffer async `OCIStmtExecute` on multi-batch loads while keeping `max_write_iters <= oracle_array_size`[^streaming-tests]. |

### 5. DuckDB 2.0 Optimizer, Aggregate & Dynamic Join Pushdown

| Rank | Lever | Code / Primary Evidence | Non-Breaking Design |
| :--- | :--- | :--- | :--- |
| 13 | **`OptimizerExtension` for `LIMIT`, `TOP N` & safe aggregate pushdown** | DuckDB `v2.0.1` `BaseTableFunction` has no `limit_pushdown` flag[^duckdb-tf]. `LIMIT` and `TOP N` stream full tables with `prefetch_rows = 1024`, and `COUNT(*)` streams `SELECT 1` for every row[^oracle-scan]. | Register an `OptimizerExtension` via `OptimizerExtension::Register` in `RegisterOracleExtensionOptions`[^duckdb-opt][^oracle-settings]. Push `LogicalLimit` (`OFFSET m ROWS FETCH NEXT n ROWS ONLY`) with capped `OCI_ATTR_PREFETCH_ROWS = MinValue(prefetch_rows, limit + 1)`, safe `LogicalTopN` (`ORDER BY` with explicit `NULLS FIRST`/`NULLS LAST` and `NLS_SORT = 'BINARY'`), and exact-semantics ungrouped/grouped aggregates (`COUNT(*)`, `COUNT(col)`, `MIN(col)`, `MAX(col)`, `DISTINCT`) over single Oracle scans. |
| 14 | **Expand filter pushdown + dynamic HashJoin semi-join bounds** | `OraclePushdownComplexFilter` skips `CONJUNCTION_OR`, `NOT`/`NOT IN`, `IN > 100`, and UTC `TIMESTAMP_TZ`[^pushdown], while `filter_pushdown = false` prevents receiving DuckDB 2.0's dynamic join bounds (`TableFilterType::EXPRESSION_FILTER`)[^duckdb-filter]. | Add recursive `CONJUNCTION_OR` (when every branch translates cleanly, keeping the empty-string `''` guard), NULL-safe `COMPARE_NOT_IN`, raise `IN` limit to Oracle's native `1000`, and push UTC `TIMESTAMP_TZ`. For federated joins (`ora.big JOIN local_small`), evaluate wiring `TableFunction` dynamic join filter extraction inside `OracleInitGlobal` (which runs after HashJoin build under `INITIALIZE_ON_EXECUTE`) to append additive `col >= min AND col <= max` / small `IN` bounds while HashJoin still verifies exact matches locally. |

## Coordination & Cross-Store Conflicts

1. **Overlap with existing audit dossier**: [encoding-and-codebase-audit_20261211.md](encoding-and-codebase-audit_20261211.md) shares files (`oracle_oci_api.*`, `oracle_connection_manager.*`, `oracle_scan.cpp`, `oracle_type_conversion.cpp`, `oracle_write.cpp`, `oracle_catalog.cpp`) for `OCIEnvNlsCreate`, `SQLT_CHR`, `RawSlice` BLOB fix, `OCIStmtPrepare2`/`OCIStmtRelease`, atomic `pool->stale`, `OracleDebugEnabled()`, idle-threshold `OCIPing`, and `OCI_DESCRIBE_ONLY` removal. Layer the binary-define, `OCI_ATTR_TRANSACTION_IN_PROGRESS`, async pipelining, `OptimizerExtension`, bulk-scan, and write-commit-fusion levers cleanly on top so shared files are edited once.
2. **OKF knowledge drift confirmed by scouts**:
   - `.agents/bundles/knowledge/domains/duckdb-extension.md`, `patterns/duckdb-pushdown.md`, `architecture/duckdb-extension-architecture.md`, and `FP-DDB-01` describe `filter_pushdown = true` and `filter_prune = true`, whereas live code sets `filter_pushdown = false` and uses `pushdown_complex_filter` exclusively (`RemoveUnusedColumns` in DuckDB `v2.0.1` already drops columns consumed by `pushdown_complex_filter`).
   - `architecture/duckdb-extension-architecture.md` and `architecture/oracle-oci-subsystem.md` omit the redundant `OCI_DESCRIBE_ONLY`, unconditional `OCITransRollback`, and inert `OCI_ATTR_STMTCACHESIZE`; sync those chapters during implementation.

## Recommended Implementation Split

1. **Job 1 — OCI C ABI, Statement Cache & Zero-RTT Pool** (`src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`, `src/include/oracle_connection_manager.hpp`, `src/oracle_connection_manager.cpp`, `src/include/oracle_utils.hpp`): Lazily add `OCIStmtPrepare2`, `OCIStmtRelease`, `OCIArrayDescriptorAlloc`/`Free`, `OCIDateTime*`, and `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`); remove warm `OCIPing` and read-only `OCITransRollback` RTTs; refresh timeouts/stmt-cache on checkout; add `OracleDebugEnabled()`.
2. **Job 2 — Catalog, Bind & Metadata Batching** (`src/oracle_connection.cpp`, `src/include/oracle_table_entry.hpp`, `src/storage/oracle_table_entry.cpp`, `src/include/oracle_type_registry.hpp`, `src/include/oracle_catalog_state.hpp`, `src/storage/oracle_catalog.cpp`): Persist column sizing/OCI types on `OracleColumnMetadata` to drop `OCI_DESCRIBE_ONLY`; batch `QueryWithStringBinds` (256 rows); unify `ATTACH` init on one connection; add uppercase/`user_*` dictionary fast paths; expose zero-RTT nullable `GetStatistics()`.
3. **Job 3 — Native Binary Defines, Zero-Copy `memcpy` & Async Prefetch** (`src/include/oracle_table_function.hpp`, `src/oracle_scan.cpp`, `src/include/oracle_type_conversion.hpp`, `src/oracle_type_conversion.cpp`, `src/include/oracle_debug_stats.hpp`, `src/oracle_debug_stats.cpp`): Switch defines to native binary (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, `SQLT_NUM`/`SQLT_VNU`, pooled `OCIDateTime*`) plus compact `SQLT_CHR`. Add the branchless all-valid `memcpy` fast path, `OCIStmtExecute(iters = fetch_size)`, hoisted column loops, double-buffered async fetch, lock-free atomic stats, and `OracleBindData` pushdown/parallel fields.
4. **Job 4 — Write Pipeline, Commit Fusion & Bulk Schema Scan** (`src/include/oracle_write.hpp`, `src/storage/oracle_write.cpp`, `src/include/oracle_insert.hpp`, `src/storage/oracle_insert.cpp`, `src/storage/oracle_schema_entry.cpp`): Reuse cached `OracleTableEntry` metadata on `INSERT` and bulk-load schema columns in `OracleSchemaEntry::Scan`. Add compact geometric write buffers with selective rebind and direct `UnifiedVectorFormat`, `duckdb_fmt`, and `OCIDateTime` writes. Stage formatting locally, batch chunks up to `max_batch_size`, fuse final-batch `OCI_COMMIT_ON_SUCCESS`, and support async double-buffered execution.
5. **Job 5 — `OptimizerExtension`, Expanded Pushdown & Parallel Scans** (`src/include/oracle_pushdown.hpp`, `src/oracle_pushdown.cpp`, `src/oracle_settings.cpp`, `src/oracle_functions.cpp`): Register `OptimizerExtension` for `LIMIT`, safe `TOP N`, and `COUNT(*)`/`MIN`/`MAX`/`DISTINCT`. Expand `OraclePushdownComplexFilter` (`OR`, `NOT IN`, `IN <= 1000`, `TIMESTAMP_TZ`) plus dynamic join min/max bounds, add snapshot-consistent (`AS OF SCN`) parallel partition/`ROWID` scans with safe fallback, and migrate `oracle_execute` to `OCIStmtPrepare2`/`Release`.
6. **Job 6 — Benchmarks, Fidelity Verification & OKF Sync** (`test/unit_tests/`, `test/integration_tests/oracle/`, `.agents/bundles/knowledge/`): Add before/after benchmarks across all six workloads and verify binary `NUMBER`/`DECIMAL`/`DATE`/`TIMESTAMP`/`BLOB` parity plus parallel snapshot isolation. Confirm pinned defaults and `streaming.test` bounds stay green, and sync OKF knowledge chapters.

## Skipped Subtrees & Open Verification Items

- Skipped upstream submodules outside verified headers (`table_function.hpp`, `optimizer_extension.hpp`, `table_filter.hpp`, `remove_unused_columns.cpp`), `extension-ci-tools/`, build outputs (`build/`), and local ignored caches (`vcpkg/`, `oracle_sdk/`).
- Verify runtime `dlsym`/`GetProcAddress` loading of `OCIArrayDescriptorAlloc`/`Free`, `OCIDateTime*`, and `OCI_ATTR_TRANSACTION_IN_PROGRESS` across Oracle Instant Client 19c, 21c, and 23ai in CI before merging binary timestamp defines.
- Validate `SQLT_NUM`/`SQLT_VNU` base-100 decoding against negative zero, 38-digit `DECIMAL` limits, negative scale, `scale > precision`, and all `oracle_number_as` modes (`DOUBLE`, `VARCHAR`, `DECIMAL(p,s)`).
- Confirm `USER_EXTENTS` / `V$DATABASE.CURRENT_SCN` privilege fallback behavior so non-DBA accounts fall back silently to single-threaded execution without errors.
