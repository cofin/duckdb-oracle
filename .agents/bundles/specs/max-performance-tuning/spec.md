---
type: Spec
flow_id: max-performance-tuning
title: "Maximum Non-Breaking Performance Optimization (2x-10x+)"
description: "Layer zero-RTT connection release, native binary OCI defines, async pipelining, catalog batching, write commit fusion, DuckDB 2.0 OptimizerExtension pushdown, and snapshot-consistent parallel scans onto duckdb-oracle on top of encoding-reliability-and-cleanup with zero breaking changes."
status: draft
state: completed
has_chapters: true
chapters:
  - zero-rtt-pool-catalog-and-binary-scans
  - write-pipeline-optimizer-and-parallel-scans
  - perf-benchmarks-fidelity-and-docs
current_chapter: null
current_task: null
planning_quality: standard
planning_degraded_reason: null
kind: Spec
parent_prd: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: 66879cd
created_at: 2026-12-11T01:45:40Z
tags: [oracle, oci, performance, duckdb, pushdown, binary-defines, parallelism]
sources:
  - id: research-perf
    resource: repo:.agents/bundles/research/performance-20pct-optimization_20261211.md
    title: "Maximum Non-Breaking Performance Optimization Audit (2x-10x+)"
  - id: sibling-spec
    resource: repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md
    title: "Prerequisite specification for encoding, reliability, statement caching, and cleanup"
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: "In-tree OCI C ABI declarations and constants"
  - id: oci-api-cpp
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: "Lazy runtime dlopen/LoadLibraryA OCI symbol loader"
  - id: conn-mgr-hdr
    resource: repo:src/include/oracle_connection_manager.hpp::OracleConnectionHandle
    title: "Connection pool handle, context, and lifecycle definitions"
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire
    title: "Connection pool checkout and release implementation"
  - id: oracle-utils
    resource: repo:src/include/oracle_utils.hpp::OCIDescriptorPtr
    title: "OCI RAII handle and descriptor helpers"
  - id: debug-stats
    resource: repo:src/oracle_debug_stats.cpp::OracleDebugRecordFetch
    title: "Fetch and write debug instrumentation counters"
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: "Metadata query execution and fetch loop"
  - id: catalog-hdr
    resource: repo:src/include/oracle_catalog_state.hpp::OracleCatalogState
    title: "Attached Oracle catalog state header"
  - id: catalog-state
    resource: repo:src/storage/oracle_catalog.cpp::OracleCatalogState::LoadPartitionMetadata
    title: "Catalog initialization, dictionary queries, and partition metadata loading"
  - id: schema-entry
    resource: repo:src/storage/oracle_schema_entry.cpp::OracleSchemaEntry::Scan
    title: "Schema table enumeration, catalog initialization, and PlanInsert"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics
    title: "Attached table column metadata loading, scan binding, and statistics"
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleScanState
    title: "Scan bind data and global scan state definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan define setup, cursor execution, and chunk fetch loop"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp
    title: "OCI buffer decoding and DuckDB vector population (PopulateOracleOutputColumn)"
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveWrite
    title: "Oracle datatype mapping and write bind policy"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteFinalize
    title: "Batched INSERT array bind, formatting, and commit pipeline"
  - id: oracle-insert
    resource: repo:src/storage/oracle_insert.cpp::PhysicalOracleInsert::Sink
    title: "PhysicalOracleInsert sink lifecycle and local state"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: "Complex filter pushdown translator"
  - id: oracle-settings
    resource: repo:src/oracle_settings.cpp::RegisterOracleExtensionOptions
    title: "Extension option and callback registration seam"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::OracleExecuteFunction
    title: "Direct DDL/DML execution and TableFunction registration"
  - id: duckdb-opt
    resource: repo:duckdb/src/include/duckdb/optimizer/optimizer_extension.hpp::OptimizerExtension
    title: "DuckDB v2.0.1 OptimizerExtension registration and plan hook"
  - id: duckdb-tf
    resource: repo:duckdb/src/include/duckdb/function/table_function.hpp::BaseTableFunction
    title: "DuckDB v2.0.1 TableFunction capability flags and init callbacks"
  - id: tuning-tests
    resource: repo:test/unit_tests/oracle/test_tuning_settings.test
    title: "Pinned default assertions for all nine Oracle tuning settings"
  - id: streaming-tests
    resource: repo:test/integration_tests/oracle/streaming.test
    title: "Streaming fetch and write array-bound instrumentation assertions"
  - id: adr-001
    resource: repo:.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md
    title: "ADR-001: In-tree OCI C ABI declarations and lazy runtime dynamic loading"
  - id: adr-002
    resource: repo:.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md
    title: "ADR-002: Configurable unconstrained NUMBER mapping and decimal text write binding"
---

# Maximum Non-Breaking Performance Optimization (2x-10x+)

<!-- truth: start -->
- Layers directly on top of sibling spec `encoding-reliability-and-cleanup` without duplicating `OCIEnvNlsCreate(873, 873)`, `NLS_SORT = 'BINARY'`, `OCIStmtPrepare2`/`OCIStmtRelease`, atomic `pool->stale`, `OracleDebugEnabled()`, 30s idle `OCIPing`, `SQLT_CHR`/`SQLCS_NCHAR`, `RawSlice` `BLOB` preservation, `ComputeOracleFetchBufferSize`, zero-RTT `OracleTableEntry::GetScanFunction`, `PopulateOracleOutputColumn`, `64B` write floor, or `DetectOracleVersionInternal` fallback[^sibling-spec][^research-perf].
- Eliminates read-only release `OCITransRollback` RTTs via `OracleConnectionHandle::transaction_dirty` plus local zero-RTT `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`, 4-byte `ub4` on `OCI_HTYPE_SESSION`), converts numeric `oracle_debug_stats` counters to lock-free `std::atomic<idx_t>`, collapses `ATTACH`/`SHOW TABLES` metadata queries, and exposes zero-RTT `NOT NULL` `BaseStatistics` (`StatsInfo::CANNOT_HAVE_NULL_VALUES`)[^conn-mgr-hdr][^debug-stats][^schema-entry][^table-entry].
- Upgrades scans to native binary OCI defines (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, `SQLT_NUM`, pre-allocated `OCIDateTime*` arrays), branchless all-valid `std::memcpy`, direct `ListVector::Reserve` `VECTOR` decoding, `OCIStmtExecute(iters = fetch_size)`, and double-buffered async prefetch after two full batches[^oracle-scan][^type-conv][^oci-api-hdr].
- Accelerates `INSERT INTO` via cached `OracleTableEntry` metadata in `PlanInsert`, pre-computed column plans, selective column rebind, direct `UnifiedVectorFormat` + `OCIDateTimeConstruct` binary `TIMESTAMP` binds, local-state formatting, cross-chunk buffering up to `max_batch_size`, final-batch `OCI_COMMIT_ON_SUCCESS` fusion (-1 RTT per `INSERT`), and double-buffered async execute[^oracle-write][^oracle-insert][^adr-002].
- Registers a DuckDB `v2.0.1` `OptimizerExtension` (`LIMIT`, `TopN`, `COUNT(*)`/`COUNT(col)`/`MIN`/`MAX`/`DISTINCT` on direct table scans), expands pushdown (`OR`, NULL-safe `NOT IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ`, dynamic HashJoin bounds under `INITIALIZE_ON_EXECUTE`), and adds snapshot-consistent (`AS OF SCN`) parallel partition and `ROWID`-range scans (`MaxThreads() > 1`) with silent single-thread fallback[^duckdb-opt][^duckdb-tf][^pushdown][^catalog-state].
- Preserves all nine pinned tuning defaults, `streaming.test` fetch/write bounds, ADR-001 lazy OCI loading, ADR-002 `FLOAT`/`DOUBLE` to `NUMBER` decimal text writes, empty-string `''` pushdown guard, `output.SetChildCardinality`, and C++17 layout rules[^tuning-tests][^streaming-tests][^adr-001][^adr-002].
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 User Impact & Performance Goals

Stacked non-breaking optimizations push `duckdb-oracle` (`v0.3.3`, DuckDB `v2.0.1`) well past a 20% gain across six core workloads without changing public SQL surfaces, tuning defaults, or numeric and timezone semantics[^research-perf]:

| Workload | Remaining Bottlenecks After Prerequisite Spec | Target Architecture Levers | Expected Gain |
| --- | --- | --- | --- |
| Warm short queries and lookups | Unconditional `OCITransRollback` on read release, two-call execute plus fetch, global mutex on debug counters | `transaction_dirty` + `OCI_ATTR_TRANSACTION_IN_PROGRESS`, `OCIStmtExecute(iters = fetch_size)`, lock-free `std::atomic<idx_t>` stats | 50%–75% lower latency (1 RTT warm path) |
| Bulk single-stream scans | `SQLT_CHR` ASCII wire encoding for numbers/dates/timestamps, per-row `VECTOR` `Value` boxing, serial SQL*Net wait and CPU work | Binary defines (`SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM`/`OCIDateTime`), OR-reduction `memcpy`, direct `ListVector::Reserve`, double-buffered async prefetch | 2x–5x higher throughput |
| Large base-table scans | Single cursor (`MaxThreads() = 1`, `init_local = nullptr`) | Snapshot-consistent (`AS OF SCN`) parallel `PARTITION ("P")` and `ROWID`-range scans via `OracleScanLocalState` with silent fallback | 2x–8x over binary single-stream scans |
| Analytical, `LIMIT`, `TopN` & federated joins | Full scans on `LIMIT`, `TopN`, `COUNT(*)`, `MIN`/`MAX`, `DISTINCT`, `OR`, `NOT IN`, `IN > 100`, `TIMESTAMP_TZ`, and HashJoin probes | DuckDB 2.0 `OptimizerExtension`, capped `OCI_ATTR_PREFETCH_ROWS`, expanded filter pushdown, dynamic HashJoin semi-join bounds | 10x–1000x faster analytical queries |
| Batched `INSERT INTO` writes | Per-`INSERT` `all_tab_columns` RTT, full rebind on single-column growth, `GetValue()`, `TO_TIMESTAMP` SQL wrapper, partial-chunk flush, separate commit RTT | Cached `PlanInsert` metadata, selective rebind, `UnifiedVectorFormat` + `OCIDateTime`, local-state formatting, cross-chunk batching, final `OCI_COMMIT_ON_SUCCESS` fusion, async write | 2x–3x higher write throughput |
| Catalog `ATTACH` & `SHOW TABLES` | 3–4 checkouts on `ATTACH`, `2N–4N` per-table queries in `OracleSchemaEntry::Scan`, 5 checkouts in `LoadPartitionMetadata`, `OR UPPER(:2)` dictionary predicates, null `GetStatistics()` | Single-connection `InitializeMetadata()` and `LoadPartitionMetadata()`, 256-row metadata fetch, bulk `all_tab_columns` schema scan, uppercase + `user_*` fast paths, `NOT NULL` `BaseStatistics` | 60%–95% faster metadata operations |

### 1.2 Prerequisite Coordination Boundary (`encoding-reliability-and-cleanup`)

This specification builds directly on the interfaces established by sibling spec `encoding-reliability-and-cleanup`[^sibling-spec]. Implementations under `max-performance-tuning` assume the following items are already landed and must not re-plan or duplicate them:

- `OCIEnvNlsCreate(..., OCI_THREADED | OCI_OBJECT | OCI_NCHAR_LITERAL_REPLACE_ON, ..., 873, 873)` and retirement of `OCIEnvCreate`.
- Session `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` alongside `TIME_ZONE = '+00:00'` and `NLS_TIMESTAMP_TZ_FORMAT`.
- `OCIStmtPrepare2` / `OCIStmtRelease`, `OCISessionBegin(..., OCI_STMT_CACHE)`, `OCIStmtPtr`, `PrepareOCIStatement`, and retirement of `AllocateOCIStatement` / `AllocateSharedOCIStatement` / `OCIStmtPrepare` and `SetOracleOutputValue`.
- Atomic `OracleConnectionPool::stale`, one-time cached `OracleDebugEnabled()`, and $O(N)$ `HasDuplicateColumnNames()`.
- 30-second idle `OCIPing` threshold, `OracleContext::last_used`, post-attach `0` timeout handling, and checkout `OCI_ATTR_CALL_TIMEOUT` / `OCI_ATTR_STMTCACHESIZE` sync.
- `SQLT_CHR` text defines, `SQLCS_NCHAR` + `OCI_CHARSET_AL32UTF8` propagation, `NVARCHAR2` `N'...'` pushdown literals, `RawSlice` trailing-`0x00` `BLOB` preservation, `ComputeOracleFetchBufferSize`, and zero-RTT `OracleTableEntry::GetScanFunction` (`OCI_DESCRIBE_ONLY` removal).
- Base `PopulateOracleOutputColumn` hoist, `OracleBindData::Equals` + `OracleSettings::operator==`, `64B` write buffer floor, `FormatOracleVector` `duckdb_fmt::memory_buffer`, `SQLT_ODT` `IsFinite()` guard, `DetectOracleVersionInternal` isolated fallback, and `configured_current_schema` persistence across `ClearCaches()`.

### 1.3 Upstream Execution Baseline & Seam Summary

- Branch and base: `main` (DuckDB `v2.0.1`, C++17, base commit `db141fb`), executed sequentially on a dedicated branch after `encoding-reliability-and-cleanup` (PR 1, `v0.3.4`/`v0.2.5`) lands, targeting a separate PR and `v0.3.5+` release.
- Fast offline verification (zero Oracle SDK required): `make release && make lint && make test-unit`.
- Live Oracle 23ai verification: `make integration` (or `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart make integration`).
- Bundle verification: `bb validate --okf --strict --workspace . --json`.

| Chapter | Owned Subsystems & Files | Primary Public Seams |
| --- | --- | --- |
| `zero-rtt-pool-catalog-and-binary-scans` | `src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`, `src/include/oracle_utils.hpp`, `src/include/oracle_connection_manager.hpp`, `src/oracle_connection_manager.cpp`, `src/include/oracle_debug_stats.hpp`, `src/oracle_debug_stats.cpp`, `src/oracle_connection.cpp`, `src/include/oracle_catalog_state.hpp`, `src/storage/oracle_catalog.cpp`, `src/storage/oracle_schema_entry.cpp`, `src/include/oracle_table_entry.hpp`, `src/storage/oracle_table_entry.cpp`, `src/include/oracle_type_registry.hpp`, `src/oracle_type_registry.cpp`, `src/include/oracle_table_function.hpp`, `src/oracle_scan.cpp`, `src/include/oracle_type_conversion.hpp`, `src/oracle_type_conversion.cpp` | `EnsureOCILoaded`, `OracleConnectionHandle`, `OracleDebugRecordFetch`, `OracleCatalog::Initialize`, `OracleSchemaEntry::Scan`, `OracleTableEntry::GetStatistics`, `OracleInitGlobal`, `OracleQueryFunction`, `PopulateOracleOutputColumn`[^oci-api-cpp][^conn-mgr-hdr][^debug-stats][^schema-entry][^table-entry][^oracle-scan][^type-conv] |
| `write-pipeline-optimizer-and-parallel-scans` | `src/include/oracle_write.hpp`, `src/storage/oracle_write.cpp`, `src/include/oracle_insert.hpp`, `src/storage/oracle_insert.cpp`, `src/storage/oracle_schema_entry.cpp` (`PlanInsert`), `src/include/oracle_optimizer.hpp`, `src/oracle_optimizer.cpp`, `CMakeLists.txt`, `src/oracle_settings.cpp`, `src/include/oracle_pushdown.hpp`, `src/oracle_pushdown.cpp`, `src/oracle_functions.cpp`, `src/include/oracle_table_function.hpp`, `src/oracle_scan.cpp`, `src/oracle_type_registry.cpp` | `OracleCatalog::PlanInsert`, `PhysicalOracleInsert`, `OracleWriteGlobalState`, `OptimizerExtension::Register`, `OraclePushdownComplexFilter`, `OracleInitLocal`, `OracleScanState::MaxThreads`[^oracle-write][^oracle-insert][^duckdb-opt][^pushdown][^oracle-settings][^oracle-funcs] |
| `perf-benchmarks-fidelity-and-docs` | `test/unit_tests/oracle/test_tuning_settings.test`, `test/integration_tests/oracle/{type_conversion,streaming,pushdown,write,write_rollback,partition_pruning,metadata}.test`, `test/integration_tests/test_connection_pool_lifecycle.test`, `scripts/benchmark_oracle.sh`, `.agents/bundles/knowledge/{architecture,patterns,decisions}/*.md` | Public SQL tests, reproducible 6-workload benchmark runner, and OKF v0.3 knowledge chapters[^tuning-tests][^streaming-tests][^adr-001][^adr-002] |

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Functional & Performance Requirements

#### Chapter 1: `zero-rtt-pool-catalog-and-binary-scans`

- **R1 (OCI Binary Datetime & Transaction-State C ABI)**: Add `struct OCIDateTime;`, `OCI_ATTR_TRANSACTION_IN_PROGRESS = 484` (`ub4`), `OCI_DTYPE_TIMESTAMP = 68`, `OCI_DTYPE_TIMESTAMP_TZ = 69`, and `OCI_DTYPE_TIMESTAMP_LTZ = 70` to `src/include/oracle_oci_api.hpp`[^oci-api-hdr]. Declare and lazily resolve `OCIArrayDescriptorAlloc`, `OCIArrayDescriptorFree`, `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset`, and `OCIDateTimeConstruct` inside `EnsureOCILoaded()` in `src/oracle_oci_api.cpp` (keeping `CMakeLists.txt` linked solely to `${CMAKE_DL_LIBS}` per ADR-001, and guarding `OCIArrayDescriptorFree` with `if (!IsOCILoaded()) return OCI_SUCCESS;` for destructor safety)[^oci-api-cpp][^adr-001]. Add an RAII `OCIDateTimeArray` wrapper in `src/include/oracle_utils.hpp`[^oracle-utils].
- **R2 (Zero-RTT Read-Only Connection Release)**: Add `bool transaction_dirty = false;` with `MarkTransactionDirty()` and `ClearTransactionDirty()` on `OracleConnectionHandle`[^conn-mgr-hdr]. Call `MarkTransactionDirty()` before write/DML execution in `OracleWriteGlobalState` and `OracleExecuteFunction`, and call `ClearTransactionDirty()` after confirmed commit or rollback[^oracle-write][^oracle-funcs]. In `~OracleConnectionHandle()`, skip `OCITransRollback` when `transaction_dirty == false` and local zero-RTT `OCIAttrGet(ctx->authp, OCI_HTYPE_SESSION, &tx_in_progress, &val_len, OCI_ATTR_TRANSACTION_IN_PROGRESS, ctx->errhp)` (`ub4 tx_in_progress = 1`) succeeds with `tx_in_progress == 0`; fall back to `OCITransRollback` whenever `transaction_dirty == true`, `tx_in_progress != 0`, or `OCIAttrGet` fails[^conn-mgr].
- **R3 (Lock-Free Debug Instrumentation Counters)**: Convert all 11 numeric counters in `src/include/oracle_debug_stats.hpp` and `src/oracle_debug_stats.cpp` to `std::atomic<idx_t>` using `fetch_add` and CAS max updates (`compare_exchange_weak`), keeping a narrow mutex only for `last_query` string updates and reads[^debug-stats].
- **R4 (Catalog, Dictionary & Zero-RTT Statistics Acceleration)**:
  - Add `OracleCatalogState::InitializeMetadata()` in `src/include/oracle_catalog_state.hpp` and `src/storage/oracle_catalog.cpp` so `OracleCatalog::Initialize()` checks out one `OracleConnection`, queries `SELECT SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA'), SYS_CONTEXT('USERENV', 'SESSION_USER') FROM DUAL` (recording `session_user` alongside `current_schema` without overwriting `ATTACH`-pinned `configured_current_schema`), and runs version detection on that same connection[^catalog-hdr][^catalog-state][^schema-entry].
  - Reuse a single `OracleConnection` across all queries in `OracleCatalogState::LoadPartitionMetadata()`[^catalog-state].
  - Raise `OracleConnection::QueryWithStringBinds()` array fetch count from `64` to `256` rows matching `OCI_ATTR_PREFETCH_ROWS = 256`[^oracle-conn].
  - Bulk-load all schema table columns (plus `num_rows` and conditional batched `all_sdo_geom_metadata` / `all_vec_columns`) in one batched query inside `OracleSchemaEntry::Scan()` to eliminate `2N–4N` per-table N+1 dictionary queries while keeping synonym resolution and `cache_generation` invalidation intact[^schema-entry][^table-entry].
  - Emit exact `owner = :1` / `table_name = :2` predicates whenever identifiers are already uppercase (avoiding Oracle `OR-EXPANSION`), and route dictionary queries to `user_*` views (`user_tab_columns`, `user_tables`, `user_objects`, `user_part_tables`, `user_tab_partitions`, `user_tab_subpartitions`, `user_part_key_columns`, `user_subpart_key_columns`, `user_vec_columns`, `user_sdo_geom_metadata`) when `owner == session_user`[^catalog-state][^table-entry].
  - Persist `ub2 oci_type = SQLT_CHR;` and `bool nullable = true;` on `OracleColumnMetadata`, expose `OracleTableEntry::GetColumnMetadata()`, implement zero-RTT `OracleTableEntry::GetStatistics()` returning `BaseStatistics::CreateUnknown(col_type)` with `stats.Set(StatsInfo::CANNOT_HAVE_NULL_VALUES)` for `nullable == false` columns (`nullptr` when nullable), and wire `tf.statistics = OracleTableScanStatistics` in `OracleTableEntry::GetScanFunction()` so DuckDB's `StatisticsPropagator` consumes those statistics directly[^table-entry][^type-reg].
- **R5 (Native Binary OCI Defines, Zero-Copy `memcpy`, Direct `VECTOR`, Direct Execute-and-Fetch & Async Prefetch)**:
  - Define scan columns natively in `OracleInitGlobal`: `BIGINT` -> `SQLT_INT` (8B), `FLOAT` -> `SQLT_BFLOAT` (4B), `DOUBLE` -> `SQLT_BDOUBLE` (8B), Oracle `DATE` (`oci_type == SQLT_DAT`) -> `SQLT_DAT` (7B), and `DECIMAL` -> `SQLT_NUM` (21B)[^oracle-scan][^type-conv]. Define `TIMESTAMP`/`TIMESTAMP_TZ`/`TIMESTAMP_LTZ` via pre-allocated `OCIDateTimeArray` (`OCI_DTYPE_TIMESTAMP*`), keep `SQLT_CHR` (with `SQLCS_NCHAR`) for text/JSON/GEOMETRY/VECTOR and `oracle_number_as = 'VARCHAR'`, and keep `SQLT_BIN` for `BLOB`.
  - Implement pure-C++ `SQLT_NUM` base-100 direct decoding into flat `int16_t` / `int32_t` / `int64_t` / `hugeint_t` vectors with exact 38-digit fidelity (handling zero, negative zero, negative scale, `scale > precision`, trailing `0x66` negative sentinel, overflow errors, and all `oracle_number_as` modes)[^type-conv][^adr-002].
  - Decode `SQLT_DAT` (7-byte excess-100 century/year, month, day, excess-1 hour/min/sec) and `OCIDateTime*` (`OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset` using `ctx->authp` as `hndl` so `TIMESTAMP_LTZ` honors session `TIME_ZONE = '+00:00'` and `TIMESTAMP_TZ` adjusts to UTC) directly into flat `timestamp_t` vectors[^type-conv].
  - Add branchless OR-reduction indicator checks (`sb2 ind_mask = 0; ind_mask |= inds[r]`) in `PopulateOracleOutputColumn`: when `ind_mask == 0`, populate `BIGINT`, `FLOAT`, and `DOUBLE` via a single `std::memcpy`, and populate Oracle `VECTOR` (`LogicalTypeId::LIST`) directly via `ListVector::Reserve` + child flat-vector writes with zero `Value` boxing, preserving `output.SetChildCardinality(rows_fetched)`[^type-conv][^oracle-scan].
  - Execute the initial scan fetch directly via `OCIStmtExecute(..., static_cast<ub4>(fetch_size), ...)` (recording the first batch with `OracleDebugRecordFetch` so `streaming.test` counts remain exact)[^oracle-scan][^streaming-tests].
  - Add a double-buffered background prefetch thread (`OCI_THREADED`) on `OracleScanState` activating only after two full batches (`full_batches >= 2`), using its own dedicated `OCIHandlePtr<OCIError>` and alternating `OracleScanBufferSlot` buffers (`slots[2]`), joined first in `~OracleScanState()` before `stmt`, descriptor arrays, and `conn_handle` teardown[^table-func-hdr][^oracle-scan].

#### Chapter 2: `write-pipeline-optimizer-and-parallel-scans`

- **R6 (Write Pipeline Acceleration, Commit Fusion & Async Multi-Batch Execute)**:
  - Pass cached `OracleTableEntry::GetColumnMetadata()` from `OracleCatalog::PlanInsert` into `PhysicalOracleInsert` and `OracleWriteBindData`, skipping per-`INSERT` `all_tab_columns` / `all_vec_columns` RTTs whenever cached metadata covers the target columns[^schema-entry][^oracle-insert][^oracle-write].
  - Pre-compute per-column write plans once on `OracleWriteBindData` (`OracleWriteColumnPlan`: vector format/dimension, binary `OCIDateTime` dtype, float-to-`NUMBER` text flag, `charset_form`) and pass `query.data()` zero-copy into `PrepareOCIStatement`[^oracle-write].
  - Grow string/binary buffers geometrically from `64B` up to `65535B` and rebind via `OCIBindByPos` + `OCIBindArrayOfStruct` only columns whose buffer grew (or on initial bind)[^oracle-write].
  - Hoist `BindColumn` type switches outside the row loop, replace `col.GetValue()` with direct `UnifiedVectorFormat` typed reads (including `LIST`/`ARRAY` child buffers for `VECTOR` and ADR-002 shortest decimal text `SQLT_CHR` + `duckdb_fmt::format` rejecting `NaN`/`Infinity` for `FLOAT`/`DOUBLE` -> `NUMBER`), and bind `TIMESTAMP`/`TIMESTAMP_TZ`/`TIMESTAMP_LTZ` via pre-allocated `OCIDateTimeArray` + `OCIDateTimeConstruct` (removing the `TO_TIMESTAMP(...)` SQL wrapper)[^oracle-write][^adr-002].
  - Format rows inside `OracleInsertLocalState` outside `sink_lock`, and buffer partial chunks across `Sink()` calls up to `max_batch_size` (`oracle_array_size`)[^oracle-insert][^oracle-write]. Flush full `max_batch_size` batches with `OCI_DEFAULT` only when incoming rows exceed buffer capacity. Fuse the final buffered flush (`1..max_batch_size` rows) with `OCI_COMMIT_ON_SUCCESS` inside `OracleWriteFinalize` (-1 RTT per non-empty `INSERT`, preserving `streaming.test` `max_write_iters <= oracle_array_size`)[^streaming-tests].
  - Add double-buffered async execution on sustained multi-batch writes (`write_batches >= 2`) using a dedicated worker `OCIHandlePtr<OCIError>`, joined and error-checked before final `OCI_COMMIT_ON_SUCCESS`, rollback, or teardown[^oracle-write].
- **R7 (DuckDB 2.0 `OptimizerExtension` for `LIMIT`, `TopN`, Aggregates & `DISTINCT`)**:
  - Implement `src/include/oracle_optimizer.hpp` and `src/oracle_optimizer.cpp`, add to `CMakeLists.txt`, and register via `OptimizerExtension::Register` inside `RegisterOracleExtensionOptions()`[^duckdb-opt][^oracle-settings].
  - Restrict rewrites to direct Oracle scans (`!bind.direct_from_sql.empty() && bind.settings.enable_pushdown`, leaving `oracle_query` raw SQL passthrough untouched so `streaming.test` stays green)[^streaming-tests].
  - Lift any static residual `LogicalGet::table_filters` back into a `LogicalFilter` above `LogicalGet` and clear `get.table_filters` while leaving `get.dynamic_filters` attached for dynamic join bounds[^duckdb-tf].
  - Push constant `LogicalLimit` (`OFFSET m ROWS FETCH NEXT n ROWS ONLY` + capped `OCI_ATTR_PREFETCH_ROWS = MinValue<ub4>(prefetch_rows, limit + 1)`), safe `LogicalTopN` (`ORDER BY` on pushdown-eligible columns with explicit `NULLS FIRST`/`NULLS LAST` matching `OrderByNullType` under `NLS_SORT = 'BINARY'`), exact-semantics ungrouped/grouped `LogicalAggregate` (`COUNT(*)`, non-distinct `COUNT(col)`, `MIN(col)`, `MAX(col)` on safe pushdown-eligible columns), and `LogicalDistinct` (`DistinctType::DISTINCT`) over single direct Oracle scans[^duckdb-opt][^oracle-scan].
- **R8 (Expanded Filter Pushdown & Dynamic HashJoin Semi-Join Bounds)**:
  - Expand `src/oracle_pushdown.cpp` to push recursive `CONJUNCTION_OR` (only when every branch translates cleanly, keeping the empty-string `''` guard across every branch), NULL-safe `COMPARE_NOT_IN` (`1..1000` non-NULL translatable constants), `COMPARE_IN` up to `1000` elements, and UTC `TIMESTAMP_TZ` literals (`TIMESTAMP 'YYYY-MM-DD HH24:MI:SS.FFFFFF +00:00'`, enabling `pushdown_eligible = true` for `TIMESTAMP_TZ`/`TIMESTAMP_LTZ` in `OracleTypeRegistry`)[^pushdown][^type-reg].
  - Enable `tf.filter_pushdown = true`, `tf.filter_prune = false`, and `tf.supports_pushdown_type = OracleSupportsPushdownType` on attached table scans and `oracle_scan` under `TableFunctionInitialization::INITIALIZE_ON_EXECUTE`[^duckdb-tf][^oracle-funcs][^table-entry].
  - In `OracleInitGlobal`, extract translatable additive dynamic join bounds (`>=`, `<=`, `=`, `>`, `<`, `IN <= 1000`, guarded by `BoundComparisonExpression::IsComparison(expr)` + 2-child arity + `BoundReferenceExpression(0)`, honoring `pushdown_eligible` and the `''` guard) from `input.filters` (`dynamic_filters` populated by HashJoin build) into extra `WHERE` clauses while HashJoin still verifies exact matches locally; leave top-level `IS NULL`/`IS NOT NULL` on known `NOT NULL` columns to `StatisticsPropagator`, and keep a single-expression `CONJUNCTION_AND` fallback DuckDB `ExpressionExecutor` path if static `PhysicalTableScan::table_filters` ever arrives with `OptimizerType::EXTENSION` disabled[^oracle-scan][^pushdown].
- **R9 (Snapshot-Consistent Parallel Partition & `ROWID`-Range Scans)**:
  - Add `OracleScanLocalState` (`init_local = OracleInitLocal`) and dynamic `OracleScanState::MaxThreads()` on attached table scans and `oracle_scan`[^table-func-hdr][^oracle-scan][^duckdb-tf].
  - Activate `MaxThreads() > 1` only for direct base tables with `estimated_rows >= 100000`, `OracleEffectiveConnectionLimit(settings) >= 2`, and no pushed `LIMIT`, `OFFSET`, `TopN`, `AGGREGATE`, or `DISTINCT`[^oracle-scan][^catalog-state].
  - Obtain one shared `CURRENT_SCN` (`V$DATABASE`, fallback `DBMS_FLASHBACK.GET_SYSTEM_CHANGE_NUMBER`), then split by `PARTITION ("P")` via `LoadPartitionMetadata()` (`>= 2` partitions) or by non-overlapping `USER_EXTENTS` / `DBA_EXTENTS` `ROWID BETWEEN CHARTOROWID('...') AND CHARTOROWID('...')` ranges (`AS OF SCN <scn>`), capped at `MinValue<idx_t>(connection_limit, 8)` workers; fall back silently to `MaxThreads() = 1` whenever SCN, partition, or extent privileges are unavailable or yield fewer than two splits[^catalog-state][^oracle-scan].

#### Chapter 3: `perf-benchmarks-fidelity-and-docs`

- **R10 (Fidelity, Concurrency & Regression Verification)**: Add offline unit and containerized Oracle integration tests in canonical `test/unit_tests/` and `test/integration_tests/oracle/` files[^tuning-tests][^streaming-tests].
  - Cover binary `SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM` edge cases (zero, negative zero, 38-digit `DECIMAL`, negative scale, `scale > precision`, all `oracle_number_as` modes), `OCIDateTime` `TIMESTAMP`/`TZ`/`LTZ` (pre-1970, microseconds, non-UTC offsets), direct `VECTOR` `ListVector` reads, and async prefetch plus `OCIStmtExecute(iters)` early teardown.
  - Cover `LIMIT`, `TopN`, `COUNT(*)`, `COUNT(col)`, `MIN`, `MAX`, `DISTINCT`, recursive `OR`, NULL-safe `NOT IN`, `IN(150)`, UTC `TIMESTAMP_TZ`, and dynamic HashJoin pushdown.
  - Cover write commit fusion, cross-chunk batching, cached `PlanInsert` metadata, binary `OCIDateTime` writes, rollback error propagation, parallel `AS OF SCN` scan parity with unprivileged fallback, zero-RTT `GetStatistics()`, pinned defaults, and `streaming.test` bounds.
- **R11 (Reproducible Benchmark Suite & OKF Knowledge Sync)**: Add `scripts/benchmark_oracle.sh` measuring latency and throughput across all six workloads, and synchronize the ten OKF knowledge documents listed in Section 3 so `bb validate --okf --strict --workspace . --json` reports zero errors[^research-perf][^adr-001].

### 2.2 Public Type, Signature & Integration Contracts

- **OCI C ABI (`src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`)**:
  - `struct OCIDateTime;`
  - `constexpr ub4 OCI_DTYPE_TIMESTAMP = 68;`, `constexpr ub4 OCI_DTYPE_TIMESTAMP_TZ = 69;`, `constexpr ub4 OCI_DTYPE_TIMESTAMP_LTZ = 70;`
  - `constexpr ub4 OCI_ATTR_TRANSACTION_IN_PROGRESS = 484;` (read on `OCI_HTYPE_SESSION` into 4-byte `ub4`, never 1-byte `bool`)
  - `sword OCIArrayDescriptorAlloc(const dvoid *parenth, dvoid **descpp, const ub4 type, ub4 array_size, const size_t xtramem_sz, dvoid **usrmempp);`
  - `sword OCIArrayDescriptorFree(dvoid **descp, const ub4 type);` (returns `OCI_SUCCESS` immediately if `!IsOCILoaded()`)
  - `sword OCIDateTimeGetDate(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, sb2 *year, ub1 *month, ub1 *day);`
  - `sword OCIDateTimeGetTime(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, ub1 *hour, ub1 *min, ub1 *sec, ub4 *fsec);`
  - `sword OCIDateTimeGetTimeZoneOffset(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, sb1 *hour, sb1 *min);`
  - `sword OCIDateTimeConstruct(dvoid *hndl, OCIError *err, OCIDateTime *datetime, sb2 year, ub1 month, ub1 day, ub1 hour, ub1 min, ub1 sec, ub4 fsec, const OraText *timezone, size_t timezone_length);`
- **RAII Descriptor Array & Member Teardown Order (`src/include/oracle_utils.hpp`, `src/include/oracle_table_function.hpp`, `src/include/oracle_write.hpp`)**:
  - `class OCIDateTimeArray`: owns `std::vector<OCIDateTime *>` and `ub4 dtype`; allocates via `OCIArrayDescriptorAlloc` and frees via `OCIArrayDescriptorFree` on destruction.
  - Preserve member declaration order in `OracleScanState`, `OracleScanLocalState`, and `OracleWriteGlobalState` (destroyed in reverse order): declare `conn_handle`/`connection` first, then worker `OCIHandlePtr<OCIError>`, then double-buffer `slots[2]` owning byte buffers and `OCIDateTimeArray`s, then `stmt`/`stmthp`, and finally async `std::thread` state. Join any async thread first inside the destructor before OCI handle teardown.
- **Connection Dirty-Transaction & Catalog Metadata Contracts (`src/include/oracle_connection_manager.hpp`, `src/include/oracle_catalog_state.hpp`, `src/include/oracle_table_entry.hpp`, `src/include/oracle_type_registry.hpp`)**:
  - `OracleConnectionHandle`: add `void MarkTransactionDirty() noexcept;` and `void ClearTransactionDirty() noexcept;`.
  - `OracleCatalogState`: add `void InitializeMetadata();`, `string GetSessionUser() const;`, and `bool IsSessionUserOwner(const string &owner) const;`.
  - `OracleColumnMetadata`: add `ub2 oci_type = SQLT_CHR;` and `bool nullable = true;`.
  - `OracleTableEntry`: add `const vector<OracleColumnMetadata> &GetColumnMetadata() const;`, return `BaseStatistics::CreateUnknown(col_type)` with `Set(StatsInfo::CANNOT_HAVE_NULL_VALUES)` from `GetStatistics()` when `!column_metadata[column_id].nullable`, and wire `tf.statistics = OracleTableScanStatistics` in `GetScanFunction()`.
- **Scan, Conversion, Optimizer & Write Contracts (`src/include/oracle_table_function.hpp`, `src/include/oracle_type_conversion.hpp`, `src/include/oracle_optimizer.hpp`, `src/include/oracle_pushdown.hpp`, `src/include/oracle_write.hpp`)**:
  - `OracleBindData`: add `optional_idx pushed_limit;`, `optional_idx pushed_offset;`, `vector<string> pushed_order_by;`, `vector<string> pushed_select_exprs;`, `vector<string> pushed_group_by;`, `bool pushed_distinct = false;`, `bool has_pushed_aggregate = false;`, `bool is_base_table = false;` (all copied in `Copy()` and compared in `Equals()`).
  - `OracleInitLocal(ExecutionContext &context, TableFunctionInitInput &input, GlobalTableFunctionState *global_state)` and `OracleSupportsPushdownType(const FunctionData &bind_data, idx_t col_idx)`.
  - `RegisterOracleOptimizerExtension(DBConfig &config)` in `src/include/oracle_optimizer.hpp`, invoked from `RegisterOracleExtensionOptions(DBConfig &config)`.
  - `bool TryExtractOracleDynamicFilters(const OracleBindData &bind, const TableFilterSet &filters, const vector<ColumnIndex> &column_indexes, vector<string> &out_clauses)` in `src/include/oracle_pushdown.hpp`.
  - `PhysicalOracleInsert`: accept optional cached `vector<OracleColumnMetadata> cached_column_metadata` passed from `OracleCatalog::PlanInsert`.
- **C++17 Code Organization**: Follow `AGENTS.md` and `.agents/skills/cpp-code/SKILL.md` in every new and modified file. Order classes `public:` -> `protected:` -> `private:` (helper methods before data members while preserving RAII member order), include own header first, confine TU-private helpers to `namespace { ... }`, match header declaration order, and pass `clang-format` and `clang-tidy`.

### 2.3 Non-Goals

- Changing any of the nine pinned tuning setting defaults in `test/unit_tests/oracle/test_tuning_settings.test` (including `oracle_array_size = 256`, `oracle_prefetch_rows = 1024`, `oracle_stmt_cache_size = 20`)[^tuning-tests].
- Streaming `> 65535`-byte LOBs via `OCILobRead2`/`OCILobWrite2` (`FP-OCI-02` `ub2` buffer bound remains intentional) or changing `LOAD oracle;` zero-SDK runtime behavior (ADR-001)[^adr-001].
- Switching `FLOAT`/`DOUBLE` writes targeting Oracle `NUMBER` away from `SQLT_CHR` shortest decimal text (ADR-002)[^adr-002].
- Rewriting raw user SQL passed to `oracle_query(...)` inside `OracleOptimizerExtension` (preserves user query semantics and `streaming.test` fetch-count assertions)[^streaming-tests].
- Pushing non-associative or precision-divergent aggregates (`SUM`, `AVG`, `STDDEV`, `STRING_AGG`), window functions, multi-table joins, `DELETE`, or `UPDATE` into Oracle SQL.
- Duplicating any fix already planned in `encoding-reliability-and-cleanup`, backporting to `feat/duckdb-v1.5.6`, or creating Git tags[^sibling-spec].

### 2.4 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| Stack corruption on `OCI_ATTR_TRANSACTION_IN_PROGRESS` | Passing 1-byte `bool` instead of 4-byte OCI `boolean` (`ub4`) to `OCIAttrGet` | Always pass `ub4 tx_in_progress = 0; ub4 val_len = sizeof(ub4);` on `OCI_HTYPE_SESSION`; on non-`OCI_SUCCESS`, fall back to `OCITransRollback` |
| `OCIError` or `OCISession` race or use-after-free in async prefetch or write worker | Sharing `ctx->errhp` or `ctx->authp` across threads or destroying `stmt`/`OCIDateTimeArray`/`conn_handle` before thread exit | Allocate a dedicated `OCIHandlePtr<OCIError>` per async worker; decode `OCIDateTime` scan columns before launching next prefetch and join the write worker before `OCIDateTimeConstruct`; join the thread first in the destructor before releasing `stmt`, freeing descriptor arrays, and returning `conn_handle` |
| `SQLT_NUM` decode precision loss or negative-sentinel bug | Mishandling 21-byte negative numbers (which omit trailing `0x66`), negative zero, `scale > precision`, or negative scale | Strip `b[len - 1] == 0x66` only when `b[len - 1] == 0x66`; decode into `uhugeint_t` with exact decimal shift and overflow check; keep `oracle_number_as = 'VARCHAR'` on `SQLT_CHR` |
| `TIMESTAMP_LTZ` / `TIMESTAMP_TZ` timezone drift under non-UTC host `TZ` | Passing `OCIEnv*` instead of `OCISession*` (`ctx->authp`) to `OCIDateTimeGet*` / `Construct` | Pass `ctx->authp` as `hndl` (honoring session `TIME_ZONE = '+00:00'`) and subtract `OCIDateTimeGetTimeZoneOffset` on `SQLT_TIMESTAMP_TZ` reads (passing `"+00:00"` on `SQLT_TIMESTAMP_TZ` writes) |
| Silent static filter drop when `filter_pushdown = true` | Residual `WHERE col = ''` placed into `LogicalGet::table_filters` without a `LogicalFilter` | Set `filter_prune = false`, lift static `get.table_filters` back into `LogicalFilter` in `OracleOptimizerExtension`, and run a fallback `ExpressionExecutor` in `OracleScanState` if static `table_filters` reaches execution |
| Broken `streaming.test` `fetch_calls >= 4` or `max_write_iters <= 3` | Pushing `COUNT(*)` into `oracle_query(...)`, omitting `OracleDebugRecordFetch` on `OCIStmtExecute(iters)`, or buffering `> oracle_array_size` | Restrict `OptimizerExtension` rewrites to direct table scans (`!direct_from_sql.empty()`); record initial `OCIStmtExecute(iters)` batch in `OracleDebugRecordFetch`; flush write batches before exceeding `max_batch_size` |
| Wrong `user_*` view query under `ATTACH ... (current_schema 'OTHER')` | Comparing `owner == current_schema` instead of `owner == session_user` | Capture `SYS_CONTEXT('USERENV', 'SESSION_USER')` during `InitializeMetadata()` and select `user_*` views only when `owner == session_user` |
| `BaseStatistics` NOT NULL ignored or falsely asserted | Omitting `tf.statistics` on `TableFunction`, erasing `col IS NULL` in `OraclePushdownComplexFilter` before `StatisticsPropagator`, or calling only `SetHasNoNull()` | Wire `tf.statistics = OracleTableScanStatistics`, construct via `BaseStatistics::CreateUnknown(type)` + `stats.Set(StatsInfo::CANNOT_HAVE_NULL_VALUES)` when `nullable == "N"`, and leave top-level `IS NULL`/`IS NOT NULL` on `NOT NULL` columns for `StatisticsPropagator` |
| Parallel scan error on unprivileged accounts or views | Missing `V$DATABASE` / `USER_EXTENTS` / `DBA_EXTENTS` privileges or non-base view target | Restrict parallel planning to base tables with `estimated_rows >= 100000` and `connection_limit >= 2`; catch any SCN/extent failure and fall back silently to `MaxThreads() = 1` |

### 2.5 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Layered native OCI binary transport + DuckDB 2.0 `OptimizerExtension` + work-stealing `OracleScanLocalState`** | Extend `repo:src/include/oracle_oci_api.hpp` with 6 lazy `OCIDateTime`/`OCIArrayDescriptor` symbols, hoist binary defines and async double-buffering inside `repo:src/oracle_scan.cpp::OracleInitGlobal` and `PopulateOracleOutputColumn` (`repo:src/oracle_type_conversion.cpp`), isolate logical plan rewrites in new `src/oracle_optimizer.cpp` registered from `repo:src/oracle_settings.cpp::RegisterOracleExtensionOptions`, and attach `OracleInitLocal` parallel workers in `repo:src/include/oracle_table_function.hpp::OracleScanState` | High — each performance lever lives in one owning module (OCI ABI, binary conversion, write sink, optimizer extension, parallel scan coordinator) | High — keeps `OracleBindData` and `OracleColumnMetadata` as the single metadata carriers with zero external dependencies and clean file separation across chapters | `4` cohesive seams (OCI/pool, scan/conversion, write sink, optimizer/pushdown) | Chosen: delivers 2x–10x+ end-to-end gains across all six workloads while preserving ADR-001 lazy loading, ADR-002 decimal write fidelity, pinned defaults, and `streaming.test` |
| **Option 2: Adopt ODPI-C (`odpi-c`) wrapper library + custom SQL parser/rewriter** | Replace in-tree declarations in `repo:src/include/oracle_oci_api.hpp` with vendored `odpi-c` and rewrite SQL strings inside `repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter` without a DuckDB `OptimizerExtension` | Medium — delegates OCI descriptor handling to third-party C wrapper | Low — duplicates C ABI loading already owned by `repo:src/oracle_oci_api.cpp::EnsureOCILoaded`, adds ~40 KLOC of third-party C to `CMakeLists.txt`, and cannot intercept `LogicalLimit`, `LogicalTopN`, `LogicalAggregate`, or `LogicalDistinct` above `LogicalGet` | `5+` adapters (ODPI shim + scan/write/catalog/pushdown bridges) | Rejected: bloats community-extension builds, conflicts with ADR-001's minimal in-tree C ABI design, and misses the 10x–1000x `LIMIT`/`TopN`/aggregate wins |
| **Option 3: Raise default tuning knobs (`oracle_array_size = 2048`, `oracle_prefetch_rows = 4096`) and retain `SQLT_CHR` text transport** | Change constants in `repo:src/oracle_settings.cpp::RegisterOracleExtensionOptions` and keep text-based `SQLT_CHR` / `TO_TIMESTAMP` paths in `repo:src/oracle_scan.cpp::OracleInitGlobal` and `repo:src/storage/oracle_write.cpp::OracleWriteFinalize` | Low — configuration tweak without addressing wire format, RTTs, or single-threaded execution | High — tiny diff, but breaks `repo:test/unit_tests/oracle/test_tuning_settings.test` and fails to fix ASCII CPU parsing, `OCITransRollback` RTT, N+1 catalog scans, or full-table transfers | `1` shallow config edit | Rejected: breaking change on pinned defaults, increases memory footprint per scan, and leaves 80%+ of network and CPU bottlenecks untouched |

## 3. Documentation & OKF Knowledge Plan

- `[10/10 files documented]` `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md` — document `OCI_ATTR_TRANSACTION_IN_PROGRESS` (`484`) zero-RTT read release, `OCIArrayDescriptorAlloc`/`Free`, `OCIDateTime*` descriptor lifecycle, and updated lazy OCI symbol count.
- `[10/10 files documented]` `.agents/bundles/knowledge/architecture/duckdb-extension-architecture.md` — document `RegisterOracleOptimizerExtension` (`LIMIT`, `TopN`, aggregates, `DISTINCT`), `OracleInitLocal` parallel `AS OF SCN` scans, `filter_pushdown = true` + static filter lifting + dynamic join bounds, zero-RTT `GetStatistics()`, and single-connection `ATTACH` / bulk schema scan.
- `[10/10 files documented]` `.agents/bundles/knowledge/patterns/oci-batch-operations.md` — document native binary defines (`SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM`/`OCIDateTime`), OR-reduction `memcpy`, `OCIStmtExecute(iters = fetch_size)`, double-buffered async prefetch/write threading, and 256-row metadata fetching.
- `[10/10 files documented]` `.agents/bundles/knowledge/patterns/duckdb-pushdown.md` — document recursive `CONJUNCTION_OR`, NULL-safe `COMPARE_NOT_IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ`, `OptimizerExtension` rewrites, and dynamic HashJoin semi-join filter extraction.
- `[10/10 files documented]` `.agents/bundles/knowledge/patterns/duckdb-write-pipeline.md` — document cached `PlanInsert` metadata, selective column rebind, binary `OCIDateTime` writes, `OracleInsertLocalState` formatting, cross-chunk buffering, final `OCI_COMMIT_ON_SUCCESS` fusion, and async multi-batch writes.
- `[10/10 files documented]` `.agents/bundles/knowledge/decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md` — refresh the in-tree OCI symbol inventory and `EnsureOCILoaded` entrypoint reference after adding the 6 `OCIDateTime`/`OCIArrayDescriptor` symbols.
- `[10/10 files documented]` `.agents/bundles/knowledge/domains/oracle-oci.md` — update fetch datatype table to binary defines and expand `OCI_COMMIT_ON_SUCCESS` scope to final-batch write commit fusion.
- `[10/10 files documented]` `.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md` — document native 21-byte `SQLT_NUM` binary reads while preserving ADR-002 decimal text writes.
- `[10/10 files documented]` `.agents/bundles/knowledge/domains/duckdb-extension.md` — replace retired `OracleWriteGlobalState::Sink` URI and update `filter_pushdown = true`, `OptimizerExtension`, and `OracleInitLocal`.
- `[10/10 files documented]` `.agents/bundles/knowledge/gotchas/type-fidelity-limitations.md` — update binary `SQLT_NUM`/`SQLT_DAT`/`OCIDateTime` fidelity notes, UTC `TIMESTAMP_TZ` pushdown, and ICU session-timezone cast behavior.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Owning Chapter | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R1, R2, R3, R4, R5 | `zero-rtt-pool-catalog-and-binary-scans` | `behavior_tdd` + `characterization` | `make release && make lint && make test-unit`; live binary scan/catalog/pool checks in `make integration` |
| R6, R7, R8, R9 | `write-pipeline-optimizer-and-parallel-scans` | `behavior_tdd` + `integration_acceptance` | `make release && make lint && make test-unit`; live write/optimizer/pushdown/parallel checks in `make integration` |
| R10 | `perf-benchmarks-fidelity-and-docs` | `integration_acceptance` + `regression_tdd` | `make test-unit && make integration` (including `TZ=America/New_York` check and pinned settings/streaming bounds) |
| R11 | `perf-benchmarks-fidelity-and-docs` | `documentation_validation` + `integration_acceptance` | `scripts/benchmark_oracle.sh`, `make lint`, and `bb validate --okf --strict --workspace . --json` |

## 5. Implementation Plan

- [x] [f2d9284] zero-rtt-pool-catalog-and-binary-scans — Zero-RTT Pool Release, Atomic Debug Stats, Catalog Batching & Native Binary Async Scans (chapters/zero-rtt-pool-catalog-and-binary-scans/spec.md)
  - **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit`
- [x] [f2d9284] write-pipeline-optimizer-and-parallel-scans — Write Pipeline Commit Fusion, DuckDB 2.0 OptimizerExtension, Expanded/Dynamic Pushdown & Parallel AS OF SCN Scans (chapters/write-pipeline-optimizer-and-parallel-scans/spec.md)
  - **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit`
- [x] [f2d9284] perf-benchmarks-fidelity-and-docs — Fidelity Regression Tests, 6-Workload Benchmark Runner & OKF Knowledge Synchronization (chapters/perf-benchmarks-fidelity-and-docs/spec.md)
  - **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit && make integration && bb validate --okf --strict --workspace . --json`

## 6. Current State & Remaining Plan Snapshot

- Active state: `completed` (`status: draft`, `planning_quality: standard`) on stacked branch `feat/max-performance-tuning` (branched from `feat/bb-setup`, PR #53)
- Prerequisite flow: `encoding-reliability-and-cleanup` (`completed`, PR #53 opened against `main`)
- Completed chapters: `3/3` (`25/25` tasks done across `zero-rtt-pool-catalog-and-binary-scans`, `write-pipeline-optimizer-and-parallel-scans`, and `perf-benchmarks-fidelity-and-docs`)
- Current chapter / task: `null` / `null`
- Verification: `make release`, `clang-format --dry-run --Werror`, `make tidy-check` (16/16), `make test-unit` (17/17), live Oracle 23ai/26ai integration suites under both `TZ=UTC` and `TZ=America/New_York` (including dual `NLS_LANG` encoding passes), live 6-workload `scripts/benchmark_oracle.sh`, and `bb validate --okf --strict --workspace . --json`
- Independent review: completed across `oracle-oci-reviewer`, `duckdb-extension-reviewer`, and `cpp-code-reviewer` with all P0/P1/P2 findings resolved and re-verified.
