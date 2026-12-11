---
type: Spec
parent_flow: max-performance-tuning
flow_id: max-performance-tuning
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Write Pipeline Commit Fusion, DuckDB 2.0 OptimizerExtension, Expanded/Dynamic Pushdown & Parallel AS OF SCN Scans"
description: "Accelerate batched Oracle INSERTs with cached metadata, off-lock formatting, binary OCIDateTime binds, cross-chunk batching, commit fusion, and async double-buffering; register a DuckDB v2.0.1 OptimizerExtension for LIMIT/TopN/aggregates/DISTINCT; expand complex and dynamic HashJoin filter pushdown; and add snapshot-consistent parallel partition and ROWID-range scans."
status: draft
state: completed
planning_status: complete
planning_quality: standard
planning_degraded_reason: null
depends_on_chapters:
  - zero-rtt-pool-catalog-and-binary-scans
replan_trigger: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
current_task: null
last_verified_checkpoint: null
last_reviewed_commit: 66879cd
created_at: 2026-12-11T01:56:26Z
updated_at: 2026-12-11T01:56:26Z
tags: [oracle, write, optimizer, pushdown, parallel-scan, duckdb]
sources:
  - id: root-spec
    resource: repo:.agents/bundles/specs/max-performance-tuning/spec.md
    title: "Root specification for Maximum Non-Breaking Performance Optimization"
  - id: research-perf
    resource: repo:.agents/bundles/research/performance-20pct-optimization_20261211.md
    title: "Maximum Non-Breaking Performance Optimization Audit (2x-10x+)"
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveWrite
    title: "Oracle datatype mapping and write bind policy"
  - id: oracle-write-hdr
    resource: repo:src/include/oracle_write.hpp::OracleWriteGlobalState
    title: "Batched INSERT bind data and global write state header"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteFinalize
    title: "Batched INSERT array bind, formatting, and commit pipeline"
  - id: oracle-insert-hdr
    resource: repo:src/include/oracle_insert.hpp::PhysicalOracleInsert
    title: "PhysicalOracleInsert operator header"
  - id: oracle-insert
    resource: repo:src/storage/oracle_insert.cpp::PhysicalOracleInsert::Sink
    title: "PhysicalOracleInsert sink lifecycle and local state"
  - id: schema-entry
    resource: repo:src/storage/oracle_schema_entry.cpp::OracleCatalog::PlanInsert
    title: "Attached catalog PlanInsert lowering seam"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: "Attached table scan function construction"
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleScanState
    title: "Scan bind data and global scan state definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan SQL construction, define setup, and cursor fetch loop"
  - id: pushdown-hdr
    resource: repo:src/include/oracle_pushdown.hpp::OraclePushdownComplexFilter
    title: "Complex filter pushdown header"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: "Complex filter pushdown SQL translator"
  - id: oracle-settings
    resource: repo:src/oracle_settings.cpp::RegisterOracleExtensionOptions
    title: "Extension option and callback registration seam"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::RegisterOracleFunctions
    title: "TableFunction registration for oracle_scan and oracle_query"
  - id: cmake
    resource: repo:CMakeLists.txt
    title: "Extension build source list and linker configuration"
  - id: duckdb-opt
    resource: repo:duckdb/src/include/duckdb/optimizer/optimizer_extension.hpp::OptimizerExtension
    title: "DuckDB v2.0.1 OptimizerExtension registration and plan hook"
  - id: duckdb-tf
    resource: repo:duckdb/src/include/duckdb/function/table_function.hpp::BaseTableFunction
    title: "DuckDB v2.0.1 TableFunction capability flags and init callbacks"
  - id: duckdb-cbr
    resource: repo:duckdb/src/include/duckdb/optimizer/column_binding_replacer.hpp::CorrelatedColumnBindingReplacer
    title: "DuckDB v2.0.1 column binding replacement utility for logical plan rewrites"
  - id: duckdb-ef
    resource: repo:duckdb/src/include/duckdb/planner/filter/expression_filter.hpp::ExpressionFilter
    title: "DuckDB v2.0.1 ExpressionFilter and optional dynamic filter helpers"
  - id: adr-002
    resource: repo:.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md
    title: "ADR-002: Configurable unconstrained NUMBER mapping and decimal text write binding"
  - id: streaming-tests
    resource: repo:test/integration_tests/oracle/streaming.test
    title: "Streaming fetch and write array-bound instrumentation assertions"
---

# Write Pipeline Commit Fusion, DuckDB 2.0 OptimizerExtension, Expanded/Dynamic Pushdown & Parallel AS OF SCN Scans

<!-- truth: start -->
- Chapter 2 delivers root requirements R6 through R9 on `main` (DuckDB `v2.0.1`), assuming Chapter 1 (`zero-rtt-pool-catalog-and-binary-scans`) has landed `OCIDateTimeArray`, `OCIDateTimeConstruct`, `OracleConnectionHandle::MarkTransactionDirty`/`ClearTransactionDirty`, `OracleTableEntry::GetColumnMetadata`, `OracleCatalogState::IsSessionUserOwner`, lock-free `oracle_debug_stats`, and native binary scan defines[^root-spec][^research-perf].
- Batched `INSERT INTO` reuses cached `OracleTableEntry` metadata from `OracleCatalog::PlanInsert`, pre-computes `OracleWriteColumnPlan`, and formats chunks in `OracleInsertLocalState` outside `sink_lock`[^oracle-write][^oracle-insert][^schema-entry]. It also binds `TIMESTAMP`/`TZ`/`LTZ` via `OCIDateTimeArray`, rebinds grown columns selectively, buffers up to `max_batch_size`, fuses final `OCI_COMMIT_ON_SUCCESS`, and pipelines async multi-batch writes while keeping ADR-002 decimal text writes[^adr-002].
- `OracleOptimizerExtension` (registered in `RegisterOracleExtensionOptions`) lifts non-optional static `LogicalGet::table_filters` into a `LogicalFilter` while stripping internal `OptionalFilter` hints and retaining `get.dynamic_filters`, then pushes `LogicalAggregate` (`COUNT(*)`, non-distinct `COUNT(col)`, `MIN`, `MAX`), `LogicalDistinct`, `LogicalTopN` (explicit `NULLS FIRST`/`LAST`), and constant `LogicalLimit` (with capped `OCI_ATTR_PREFETCH_ROWS`) on direct table scans only (leaving `oracle_query` and `streaming.test` untouched)[^duckdb-opt][^duckdb-cbr][^streaming-tests].
- Filter pushdown expands to recursive `CONJUNCTION_OR` (all-or-nothing, preserving empty-string `''` guard), NULL-safe `COMPARE_NOT_IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ` literals, and additive HashJoin dynamic bounds (`TryExtractOracleDynamicFilters`) extracted in `OracleInitGlobal` under `INITIALIZE_ON_EXECUTE`, backed by a defensive static-filter `ExpressionExecutor` fallback[^pushdown][^duckdb-ef][^oracle-scan].
- Large base-table scans (`estimated_rows >= 100000`, `connection_limit >= 2`, no pushed `LIMIT`/`OFFSET`/`TopN`/`AGGREGATE`/`DISTINCT`) run snapshot-consistent (`AS OF SCN`) parallel partition (`PARTITION ("P")`) or `ROWID`-range (`USER_EXTENTS`/`DBA_EXTENTS` + `DBMS_ROWID.ROWID_CREATE`) scans via `OracleInitLocal` and `OracleScanState::MaxThreads()`, falling back silently to `MaxThreads() = 1` when privileges or splits are unavailable[^table-func-hdr][^oracle-scan][^duckdb-tf].
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & Non-Goals

This chapter delivers the four execution, write, optimizer, and parallelism levers (R6–R9) of `max-performance-tuning` on top of Chapter 1's binary OCI transport and zero-RTT pool foundations[^root-spec][^research-perf].

- **In scope (R6–R9)**:
  - **R6 (Write Pipeline Acceleration)**: Reuse cached `OracleTableEntry::GetColumnMetadata()` from `OracleCatalog::PlanInsert`, pre-compute `OracleWriteColumnPlan`, prepare `query.data()` zero-copy, and format via `UnifiedVectorFormat` inside `OracleInsertLocalState` outside `sink_lock`[^oracle-write][^oracle-insert][^schema-entry]. Bind `TIMESTAMP`/`TZ`/`LTZ` via `OCIDateTimeArray`, grow buffers geometrically from `64B` with selective rebind, buffer up to `max_batch_size`, fuse final `OCI_COMMIT_ON_SUCCESS` in `OracleWriteFinalize`, and pipeline sustained multi-batch loads (`write_batches >= 2`).
  - **R7 (DuckDB 2.0 `OptimizerExtension`)**: New `src/include/oracle_optimizer.hpp` and `src/oracle_optimizer.cpp` registered in `RegisterOracleExtensionOptions` and compiled via `CMakeLists.txt`, lifting static residual `table_filters` before pushing `LogicalAggregate` (`COUNT(*)`, non-distinct `COUNT(col)`, `MIN(col)`, `MAX(col)`), `LogicalDistinct`, `LogicalTopN`, and `LogicalLimit` (with capped `OCI_ATTR_PREFETCH_ROWS`) on direct Oracle scans only[^duckdb-opt][^oracle-settings][^cmake].
  - **R8 (Expanded & Dynamic HashJoin Pushdown)**: Recursive `CONJUNCTION_OR` (all branches translatable, preserving empty-string `''` guard), NULL-safe `COMPARE_NOT_IN`, `COMPARE_IN <= 1000`, UTC `TIMESTAMP_TZ` literals (`pushdown_eligible = true` for `TIMESTAMP_TZ`/`TIMESTAMP_LTZ`), `filter_pushdown = true` + `filter_prune = false` + `supports_pushdown_type = OracleSupportsPushdownType`, dynamic HashJoin bound extraction in `OracleInitGlobal` (`TryExtractOracleDynamicFilters`), and defensive fallback static-filter evaluation via `ExpressionExecutor`[^pushdown][^type-reg][^table-entry][^oracle-funcs].
  - **R9 (Snapshot-Consistent Parallel Scans)**: `OracleScanStreamState` extraction, `OracleScanLocalState` (`OracleInitLocal`), dynamic `OracleScanState::MaxThreads()`, shared `CURRENT_SCN` lookup (`V$DATABASE` -> `DBMS_FLASHBACK.GET_SYSTEM_CHANGE_NUMBER`), parallel `PARTITION ("P")` and `USER_EXTENTS`/`DBA_EXTENTS` `ROWID BETWEEN CHARTOROWID(...) AND CHARTOROWID(...)` splits under `AS OF SCN`, and silent single-thread fallback when unprivileged or fewer than two splits exist[^table-func-hdr][^oracle-scan].
- **Out of scope (owned by sibling chapters or non-goals)**:
  - OCI ABI symbol loading (`OCIArrayDescriptorAlloc`/`Free`, `OCIDateTime*`, `OCI_ATTR_TRANSACTION_IN_PROGRESS`), read-only `~OracleConnectionHandle` rollback skip, lock-free `oracle_debug_stats`, catalog `InitializeMetadata`, bulk schema scan, zero-RTT `GetStatistics()`, and binary scan defines/async prefetch (completed in Chapter 1 `zero-rtt-pool-catalog-and-binary-scans`).
  - Live integration regression tests, `scripts/benchmark_oracle.sh`, and OKF knowledge updates (owned by Chapter 3 `perf-benchmarks-fidelity-and-docs`).
  - Altering any pinned default setting (`oracle_array_size = 256`, `oracle_prefetch_rows = 1024`), altering ADR-002 `FLOAT`/`DOUBLE` to `NUMBER` decimal text writes, rewriting `oracle_query(...)` raw SQL in `OracleOptimizerExtension`, or pushing `SUM`/`AVG`/`STDDEV`/`STRING_AGG`/window functions/multi-table joins/`UPDATE`/`DELETE`[^adr-002][^streaming-tests].

### 1.2 Code Analysis & Seam Summary

| Area | Files Examined | Public Seam and Dependency Category |
| --- | --- | --- |
| Write bind policy & TZ eligibility | `src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveWrite` | Pure datatype policy for `SQLT_TIMESTAMP*` write binds and `TIMESTAMP_TZ`/`LTZ` pushdown eligibility; no network I/O[^type-reg] |
| Complex & dynamic filter pushdown | `src/include/oracle_pushdown.hpp`, `src/oracle_pushdown.cpp::OraclePushdownComplexFilter` | Predicate translation (`OR`, `NOT IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ`), `OracleSupportsPushdownType`, and `TryExtractOracleDynamicFilters`[^pushdown-hdr][^pushdown] |
| Write sink & async commit pipeline | `src/include/oracle_write.hpp`, `src/storage/oracle_write.cpp`, `src/include/oracle_insert.hpp`, `src/storage/oracle_insert.cpp`, `src/storage/oracle_schema_entry.cpp::OracleCatalog::PlanInsert` | `INSERT INTO` metadata reuse, off-lock formatting, binary `OCIDateTime`, cross-chunk buffering, final commit fusion, and async worker[^oracle-write-hdr][^oracle-write][^oracle-insert-hdr][^oracle-insert][^schema-entry] |
| DuckDB 2.0 `OptimizerExtension` | `src/include/oracle_optimizer.hpp`, `src/oracle_optimizer.cpp`, `CMakeLists.txt`, `src/oracle_settings.cpp::RegisterOracleExtensionOptions` | Logical plan rewrite hook for static filter lifting, `LIMIT`, `TopN`, safe aggregates, and `DISTINCT`[^duckdb-opt][^duckdb-cbr][^oracle-settings][^cmake] |
| Scan SQL assembly & parallel `AS OF SCN` execution | `src/include/oracle_table_function.hpp`, `src/oracle_scan.cpp::OracleInitGlobal`, `src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction`, `src/oracle_functions.cpp::RegisterOracleFunctions` | `oracle_scan`, attached table scans, `OracleInitLocal`, dynamic join filtering, and parallel partition/`ROWID` work stealing[^table-func-hdr][^oracle-scan][^table-entry][^oracle-funcs] |

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Chapter Requirements (R6–R9)

- **R6 (Write Pipeline Acceleration, Commit Fusion & Async Multi-Batch Execute)**:
  - Pass `OracleTableEntry::GetColumnMetadata()` from `OracleCatalog::PlanInsert` into `PhysicalOracleInsert` and `OracleWriteBindData::cached_column_metadata`, skipping `all_tab_columns`/`all_vec_columns` RTTs when every target column matches cache[^schema-entry][^oracle-insert][^oracle-write]. Preserve case-folded ambiguity errors and fall back cleanly when cache is empty or partial.
  - Pre-compute `vector<OracleWriteColumnPlan> column_plans` once in `PrepareOracleWriteBindData`, storing column kind, `bind_type`, `datetime_dtype` (`OCI_DTYPE_TIMESTAMP`/`_TZ`/`_LTZ`), `charset_form`, and parsed `VECTOR` metadata (`vector_is_float64`, `vector_expected_dim`, `vector_unsupported_format`)[^oracle-write-hdr][^oracle-write].
  - Update `OracleTypeRegistry::ResolveWrite` to bind Oracle `TIMESTAMP`, `TIMESTAMP WITH TIME ZONE`, and `TIMESTAMP WITH LOCAL TIME ZONE` targets as `SQLT_TIMESTAMP`, `SQLT_TIMESTAMP_TZ`, and `SQLT_TIMESTAMP_LTZ` for temporal DuckDB inputs, dropping the `TO_TIMESTAMP(...)` SQL wrapper in `OracleWritePlaceholderSQL` while preserving `SQLT_CHR` + `duckdb_fmt::format` (rejecting `NaN`/`Infinity`) for `FLOAT`/`DOUBLE` targeting Oracle `NUMBER`/`FLOAT`[^type-reg][^adr-002].
  - Move chunk formatting out of `sink_lock` into `OracleInsertLocalState` via `OracleWritePrepareChunk`[^oracle-write][^oracle-insert]. Hoist column switches outside row loops, read typed vectors via `UnifiedVectorFormat` (direct `Decimal::ToString`, `ListVector`/`ArrayVector` child extraction into `duckdb_fmt::memory_buffer`, and flat packed char arenas), and validate finite values before acquiring `sink_lock`.
  - Buffer partial chunks across `Sink()` calls inside the active `OracleWriteBufferSet` up to `max_batch_size` (`oracle_array_size`). Grow variable-length buffers geometrically from `64B` up to `65535B` while preserving already-staged rows, and rebind via `OCIBindByPos` + `OCIBindArrayOfStruct` only columns whose buffer grew (or when switching buffer sets). Flush full `max_batch_size` batches with `OCI_DEFAULT` only when incoming rows exceed buffer capacity, and fuse the final buffered flush (`1..max_batch_size` rows) with `OCI_COMMIT_ON_SUCCESS` inside `OracleWriteFinalize` (-1 RTT per `INSERT`), keeping `max_write_iters <= oracle_array_size`[^oracle-write][^streaming-tests].
  - Add double-buffered async execute (`std::array<OracleWriteBufferSet, 2> buffer_sets` + dedicated `OCIHandlePtr<OCIError> worker_errhp`) activating once `write_batches >= 2` on `OCI_DEFAULT` flushes. Always join the worker and propagate any stored `std::exception_ptr` before rebinding `stmthp`, final `OCI_COMMIT_ON_SUCCESS`, rollback, or destructor teardown. Mark `connection->MarkTransactionDirty()` before the first execute and `connection->ClearTransactionDirty()` on confirmed commit[^oracle-write-hdr][^oracle-write].
- **R7 (DuckDB 2.0 `OptimizerExtension` for `LIMIT`, `TopN`, Aggregates & `DISTINCT`)**:
  - Implement `RegisterOracleOptimizerExtension(DBConfig &config)` in `src/include/oracle_optimizer.hpp` and `src/oracle_optimizer.cpp`, compile via `CMakeLists.txt`, and invoke from `RegisterOracleExtensionOptions`[^duckdb-opt][^oracle-settings][^cmake].
  - Phase 1 (bottom-up): on every Oracle `LogicalGet`, strip internal `OptionalFilter` expressions (such as TopN dynamic hints) from `get.table_filters`, lift any remaining non-optional static expressions into a `LogicalFilter` directly above `LogicalGet`, and call `get.table_filters.ClearFilters()` while leaving `get.dynamic_filters` intact[^duckdb-ef].
  - Phase 2 (bottom-up): rewrite only direct Oracle scans (`!bind.direct_from_sql.empty() && bind.settings.enable_pushdown && !HasDuplicateColumnNames(...) && !get.ordinality_idx.IsValid() && !get.extra_info.sample_options && get.children.empty()`), never `oracle_query(...)`:
    - `LogicalAggregate` over bare `LogicalGet` (no `dynamic_filters`, no prior limit/order/aggregate/distinct, `grouping_functions.empty()`, `grouping_sets.size() <= 1`): push ungrouped or grouped `COUNT(*)`, non-distinct `COUNT(col)`, `MIN(col)`, `MAX(col)` on `pushdown_eligible` columns, updating `LogicalGet` output schema and remapping ancestor bindings via `CorrelatedColumnBindingReplacer`[^duckdb-cbr].
    - `LogicalDistinct` (`DistinctType::DISTINCT`, no `order_by`) over bare `LogicalGet` where all projected targets are `pushdown_eligible`: set `bind.pushed_distinct = true`.
    - `LogicalTopN` over bare `LogicalGet` (or through a `LogicalProjection` over bare `LogicalGet`, no prior limit/order/aggregate): push `ORDER BY` on `pushdown_eligible` columns using `DBConfig::ResolveOrder` and `DBConfig::ResolveNullOrder` to emit explicit `ASC`/`DESC` + `NULLS FIRST`/`NULLS LAST`, plus `pushed_limit` / `pushed_offset`.
    - Constant `LogicalLimit` (`CONSTANT_VALUE` limit and/or offset, no percentages or expressions) over bare `LogicalGet` (or through `LogicalProjection`, including over pushed aggregates or `DISTINCT`): set `bind.pushed_limit` / `bind.pushed_offset`.
  - In `OracleInitGlobal`, build Oracle SQL with `SELECT [DISTINCT] ... [WHERE ...] [GROUP BY ...] [ORDER BY ...] [OFFSET m ROWS] [FETCH NEXT n ROWS ONLY]` and cap `OCI_ATTR_PREFETCH_ROWS = MinValue<ub4>(effective_prefetch_rows, static_cast<ub4>(MinValue<idx_t>(limit + 1, NumericLimits<ub4>::Maximum())))` and `fetch_size = MinValue<idx_t>(effective_array_size, MaxValue<idx_t>(1, limit))` when `bind.pushed_limit.IsValid()`[^oracle-scan].
- **R8 (Expanded Filter Pushdown & Dynamic HashJoin Semi-Join Bounds)**:
  - Enable `pushdown_eligible = true` for `TIMESTAMP_TZ` and `TIMESTAMP_LTZ` in `OracleTypeRegistry::ResolveMetadata` and `ResolveOciDescribe`[^type-reg].
  - Expand `src/oracle_pushdown.cpp` with depth-bounded recursive `TryExtractPredicate` supporting `CONJUNCTION_OR` (only when every branch translates cleanly, keeping the empty-string `''` guard across every branch) and nested `CONJUNCTION_AND`, NULL-safe `COMPARE_NOT_IN` (`1..1000` non-NULL translatable constants), `COMPARE_IN` up to `1000` constants, and UTC `TIMESTAMP_TZ` literals (`TIMESTAMP 'YYYY-MM-DD HH24:MI:SS.FFFFFF +00:00'`)[^pushdown].
  - Wire `tf.filter_pushdown = true`, `tf.filter_prune = false`, `tf.supports_pushdown_type = OracleSupportsPushdownType`, and `tf.global_initialization = TableFunctionInitialization::INITIALIZE_ON_EXECUTE` on attached table scans and `oracle_scan` (keeping `oracle_query` on `filter_pushdown = false`)[^duckdb-tf][^table-entry][^oracle-funcs].
  - Implement `TryExtractOracleDynamicFilters` (guarding `BoundComparisonExpression::IsComparison(expr) && func.GetChildren().size() == 2` and verifying the non-constant operand is `BoundReferenceExpression(0)` before calling `TryGetColumnConstantComparison`) and invoke it in `OracleInitGlobal` on `input.filters` to append translatable additive HashJoin bounds (`=`, `>=`, `<=`, `>`, `<`, `IN <= 1000`) into `WHERE`. Leave top-level `IS NULL`/`IS NOT NULL` on known `NOT NULL` columns for `StatisticsPropagator`, and keep a single-expression `CONJUNCTION_AND` fallback `ExpressionExecutor` on `OracleScanState` if non-optional static `PhysicalTableScan::table_filters` ever arrives with `OptimizerType::EXTENSION` disabled[^pushdown][^oracle-scan].
- **R9 (Snapshot-Consistent Parallel Partition & `ROWID`-Range Scans)**:
  - Refactor single-stream OCI cursor ownership into `OracleScanStreamState`, add `OracleScanLocalState` and `OracleInitLocal`, and register `init_local = OracleInitLocal` on attached table scans and `oracle_scan`[^table-func-hdr][^oracle-scan][^table-entry][^oracle-funcs].
  - Activate `OracleScanState::MaxThreads() > 1` only when `bind.is_base_table && bind.estimated_rows >= 100000`, `OracleEffectiveConnectionLimit(bind.settings) >= 2`, no existing `AS OF` clause in `direct_from_sql`, and no pushed `LIMIT`/`OFFSET`/`TopN`/`AGGREGATE`/`DISTINCT`.
  - Plan splits on a temporary connection released before workers start, fetching one shared `CURRENT_SCN` (`V$DATABASE`, fallback `DBMS_FLASHBACK.GET_SYSTEM_CHANGE_NUMBER`). Split by `PARTITION ("P") AS OF SCN <scn>` via `LoadPartitionMetadata()` (`>= 2` partitions and strictly below `OracleEffectiveMetadataResultLimit` so no trailing partitions drop) or by `<= 16` non-intersecting `USER_EXTENTS`/`DBA_EXTENTS` block ranges covering 100% of table extents via `DBMS_ROWID.ROWID_CREATE(1, obj_id, lo_rfno, lo_blk, 0)`..`DBMS_ROWID.ROWID_CREATE(1, obj_id, hi_rfno, hi_blk, 32767)` (`ROWID BETWEEN CHARTOROWID('...') AND CHARTOROWID('...')` under `AS OF SCN <scn>`). Cap workers at `MinValue<idx_t>(connection_limit, 8)`, catching any privilege or metadata error silently to fall back to `MaxThreads() = 1`[^oracle-scan].

### 2.2 Public Type, Signature & Integration Contracts

- **Write Pipeline (`src/include/oracle_write.hpp`, `src/include/oracle_insert.hpp`)**:
  - `enum class OracleWriteColumnKind : uint8_t` and `struct OracleWriteColumnPlan` stored in `vector<OracleWriteColumnPlan> OracleWriteBindData::column_plans`.
  - `vector<OracleColumnMetadata> OracleWriteBindData::cached_column_metadata;` populated from `PhysicalOracleInsert` (which adds defaulted `vector<OracleColumnMetadata> cached_column_metadata = {}` constructor parameter).
  - `struct OracleFormattedColumn`, `struct OracleFormattedChunk`, and `struct OracleWriteLocalState` owned by `OracleInsertLocalState`.
  - `void OracleWritePrepareChunk(ClientContext &context, const OracleWriteBindData &bind_data, OracleWriteLocalState &lstate, DataChunk &input);`
  - `void OracleWriteSinkFormatted(ExecutionContext &context, OracleWriteBindData &bind_data, OracleWriteGlobalState &gstate, OracleWriteLocalState &lstate);` (wraps `gstate.SinkFormatted(...)` in `try/catch { gstate.RollbackUncommitted(); throw; }`).
  - Retire `OracleWriteSink(...)` in `t08` once `PhysicalOracleInsert::Sink` calls `OracleWritePrepareChunk` + `OracleWriteSinkFormatted` directly.
  - `OracleWriteGlobalState` member order (destroyed in reverse): `connection`, `worker_errhp`, `std::array<OracleWriteBufferSet, 2> buffer_sets`, `stmthp`, async thread/mutex/condvar state. Join worker first inside `~OracleWriteGlobalState()`.
- **Pushdown & Optimizer (`src/include/oracle_pushdown.hpp`, `src/include/oracle_optimizer.hpp`)**:
  - `bool OracleSupportsPushdownType(const FunctionData &bind_data, idx_t col_idx);`
  - `bool TryExtractOracleDynamicFilters(const OracleBindData &bind, const TableFilterSet &filters, const vector<ColumnIndex> &column_indexes, vector<string> &out_clauses);`
  - `void RegisterOracleOptimizerExtension(DBConfig &config);`
- **Scan & Parallel Execution (`src/include/oracle_table_function.hpp`)**:
  - `OracleBindData` additions (all copied in `Copy()` and compared in `Equals()`): `optional_idx pushed_limit;`, `optional_idx pushed_offset;`, `vector<string> pushed_order_by;`, `vector<string> pushed_select_exprs;`, `vector<string> pushed_group_by;`, `bool pushed_distinct = false;`, `bool has_pushed_aggregate = false;`, `bool is_base_table = false;`, `bool owner_is_session_user = false;`, `string schema_name;`, `string table_name;`, `shared_ptr<OracleCatalogState> catalog_state;`.
  - `string BuildOracleScanQuery(const OracleBindData &bind, const vector<idx_t> &active_bind_cols, const vector<string> &extra_where_clauses = {}, const string &from_override = "");`
  - `struct OracleParallelSplit { string from_sql; string extra_where; };`
  - `struct OracleScanStreamState` and `struct OracleScanLocalState : public LocalTableFunctionState`.
  - `unique_ptr<LocalTableFunctionState> OracleInitLocal(ExecutionContext &context, TableFunctionInitInput &input, GlobalTableFunctionState *global_state);`
- **C++17 Code Organization**: Every new and modified file follows `AGENTS.md` and `.agents/skills/cpp-code/SKILL.md` (own header first in `.cpp`, `public:` -> `protected:` -> `private:`, anonymous `namespace { ... }` for TU-private helpers, method definitions matching header order, strict RAII destruction order, `clang-format` + `clang-tidy` clean).

### 2.3 Non-Goals & Failure Modes

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| `LogicalTopN` pushdown blocked or corrupted by DuckDB's optional TopN filter | Lifting `OptionalFilter(DynamicFilter)` placed in `get.table_filters` by DuckDB `TopN` optimizer into a `LogicalFilter` | Strip `ExpressionFilter::IsOptionalExpression` branches in Phase 1 before lifting non-optional static filters; keep non-optional filters in `LogicalFilter` so `TopN`/`LIMIT`/`Aggregate` never push past residual `WHERE` predicates |
| Broken `ColumnBinding`s after pushing grouped `LogicalAggregate` | Replacing two-index `LogicalAggregate` (`group_index` + `aggregate_index`) with single-index `LogicalGet` without updating parent refs | Record `old_bindings = aggr.GetColumnBindings()` and `new_bindings = get.GetColumnBindings()` in `CorrelatedColumnBindingReplacer` and run `replacer.VisitOperator(*root_plan)` before returning |
| Invalidated `dynamic_filters` projection indices on aggregate pushdown | Rewriting `get.SetColumnIds(...)` when `get.dynamic_filters` already references original `ProjectionIndex` positions | Guard `TryPushdownAggregate` with `!get.dynamic_filters` |
| `OCIStmt` / `OCIError` / `OCISession` race or lost exception in async multi-batch writes | Rebinding `stmthp`, calling `OCIDateTimeConstruct(ctx->authp, ...)` while worker executes, or sharing `ctx->errhp` across threads | Allocate dedicated `worker_errhp`; join worker before `OCIDateTimeConstruct` on datetime tables and always join worker and rethrow stored `std::exception_ptr` (after `RollbackUncommitted()`) before rebinding `stmthp`, final `OCI_COMMIT_ON_SUCCESS`, or teardown |
| Buffer-growth data loss during cross-chunk write buffering | Resizing `char_buffer` when `staged_rows > 0` without repacking existing rows at the new `element_size` | Allocate new buffer at `new_size`, copy `staged_rows` entries from `old_size` stride to `new_size` stride, swap buffer, and set `col_buf.needs_rebind = true` |
| Connection pool deadlock on `oracle_connection_limit = 2` during parallel scan | Holding an open global `conn_handle` on `OracleScanState` while two parallel worker threads acquire connections | Release the temporary planning connection before returning from `OracleInitGlobal` and keep `single_stream == nullptr` in parallel mode so all pooled connections serve worker threads |
| `ORA-01410` or unprivileged `ORA-00942` during parallel `ROWID`/SCN planning | Passing row index `> 32767` to `DBMS_ROWID.ROWID_CREATE`, querying `V$DATABASE`/`DBA_EXTENTS` without privilege, or scanning an IOT/view | Pass `0` and `32767` to `DBMS_ROWID.ROWID_CREATE`, require `o.data_object_id IS NOT NULL AND e.segment_type = 'TABLE'`, try `DBMS_FLASHBACK.GET_SYSTEM_CHANGE_NUMBER` fallback, and catch all planning errors silently to fall back to `MaxThreads() = 1` |
| Broken `streaming.test` or ADR-002 decimal write fidelity | Rewriting `oracle_query` in `OracleOptimizerExtension`, buffering `> oracle_array_size`, or binding `FLOAT`/`DOUBLE` -> `NUMBER` as `SQLT_BDOUBLE` | Restrict `OptimizerExtension` to `!bind.direct_from_sql.empty()`; flush full `max_batch_size` batches before exceeding capacity; preserve ADR-002 `SQLT_CHR` + `duckdb_fmt::format` rejecting `NaN`/`Infinity` |

### 2.4 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Dedicated `OracleOptimizerExtension` + off-lock `OracleWriteLocalState` + work-stealing `OracleScanLocalState`** | Isolate logical rewrites in `src/oracle_optimizer.cpp` (`RegisterOracleOptimizerExtension`), keep `OracleWriteBindData`/`OracleWriteGlobalState` owning commit fusion and async buffers (`repo:src/storage/oracle_write.cpp::OracleWriteFinalize`), expand `repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter` with `TryExtractOracleDynamicFilters`, and reuse `OracleScanStreamState` inside `OracleScanLocalState` (`repo:src/oracle_scan.cpp::OracleInitGlobal`) | High — each subsystem owns one clear boundary (`optimizer`, `pushdown`, `write`, `parallel scan`) | High — `OracleBindData` and `OracleWriteBindData` carry all plan state; tasks edit separate files per step | `4` cohesive seams (type policy, pushdown, write sink, optimizer + parallel scan) | Chosen: achieves 2x–3x faster writes, 10x–1000x faster analytical/`LIMIT`/join queries, and 2x–8x faster large-table scans while keeping `oracle_query`, `streaming.test`, and ADR-002 intact |
| **Option 2: Rewrite `LIMIT`/aggregates via DuckDB `table_function_bind_replace_t` + synchronous single-buffer writes** | Attempt SQL rewriting during bind in `repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction` and keep synchronous `sink_lock`-held formatting in `repo:src/storage/oracle_write.cpp::OracleWriteFinalize` | Low — `bind_replace` runs before parent `LogicalLimit`/`LogicalTopN`/`LogicalAggregate` operators even exist | Low — cannot inspect parent plan nodes or lift `table_filters` cleanly, and serializes chunk formatting behind `sink_lock` | `2` shallow hooks | Rejected: structurally incapable of pushing `LIMIT`, `TopN`, `COUNT(*)`, `MIN`/`MAX`, or `DISTINCT`, and forfeits off-lock formatting and async write throughput |
| **Option 3: Parallelize scans via `ROWNUM`/`MOD(ORA_HASH(...))` predicates without `AS OF SCN`** | Split `repo:src/oracle_scan.cpp::OracleInitGlobal` across workers using `WHERE MOD(ORA_HASH(pk), N) = k` without `AS OF SCN` or `USER_EXTENTS`/`PARTITION` metadata | Low — scans the entire table `N` times on Oracle server and lacks cross-worker read consistency | Medium — smaller planning code, but multiplies Oracle server I/O by `N` and risks duplicate or missing rows under concurrent DML | `1` query-wrapper adapter | Rejected: degrades Oracle server CPU/I/O by `Nx` and breaks snapshot consistency when concurrent writes occur |

## 3. Documentation & OKF Knowledge Plan

- `[0/0 files documented]` No documentation or OKF knowledge files are modified in Chapter 2; Chapter 3 (`perf-benchmarks-fidelity-and-docs`) synchronizes `architecture/duckdb-extension-architecture.md`, `patterns/duckdb-pushdown.md`, `patterns/duckdb-write-pipeline.md`, and `patterns/oci-batch-operations.md` after full live integration and benchmark verification.

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Owning Task | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R6 (`SQLT_TIMESTAMP*` write policy), R8 (`TIMESTAMP_TZ`/`LTZ` pushdown eligibility) | `write-pipeline-optimizer-and-parallel-scans:t01` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R8 (recursive `OR`, NULL-safe `NOT IN`, `IN <= 1000`, UTC `TIMESTAMP_TZ`, `OracleSupportsPushdownType`, `TryExtractOracleDynamicFilters`) | `write-pipeline-optimizer-and-parallel-scans:t02` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R6 (cached write metadata, pre-computed `OracleWriteColumnPlan`, zero-copy prepare, off-lock `UnifiedVectorFormat`, binary `OCIDateTime` writes) | `write-pipeline-optimizer-and-parallel-scans:t03` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R7 & R8 (`OracleBindData` pushdown fields, SQL assembly, capped prefetch, dynamic join filter extraction, fallback static `ExpressionExecutor`) | `write-pipeline-optimizer-and-parallel-scans:t04` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R6 (geometric buffer growth, selective column rebind, cross-chunk batching, final `OCI_COMMIT_ON_SUCCESS` fusion, async double-buffered execute) | `write-pipeline-optimizer-and-parallel-scans:t05` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R7 (DuckDB 2.0 `OracleOptimizerExtension`: static filter lifting, `LogicalAggregate`, `LogicalDistinct`, `LogicalTopN`, `LogicalLimit`, `CMakeLists.txt`) | `write-pipeline-optimizer-and-parallel-scans:t06` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R9 (`OracleScanStreamState`, `OracleScanLocalState`, `OracleInitLocal`, dynamic `MaxThreads()`, shared `AS OF SCN` partition/`ROWID`-range parallel scans & silent fallback) | `write-pipeline-optimizer-and-parallel-scans:t07` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R6 (`OracleCatalog::PlanInsert` cached metadata pass-through & `OracleInsertLocalState` off-lock chunk preparation) | `write-pipeline-optimizer-and-parallel-scans:t08` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R7, R8 & R9 (wire `RegisterOracleOptimizerExtension`, `filter_pushdown = true`/`filter_prune = false`/`supports_pushdown_type`, and `OracleInitLocal` on attached scans and `oracle_scan`) | `write-pipeline-optimizer-and-parallel-scans:t09` | `integration_acceptance` | `make release && make lint && make test-unit` |

## 5. Implementation Plan

### Step 1: Registry Policy & Expanded/Dynamic Filter Pushdown (parallel, separate files)

- [x] [d90772d] t01 — Enable binary TIMESTAMP write bind types and TIMESTAMP_TZ/LTZ pushdown in OracleTypeRegistry (tasks/t01-registry-binary-timestamp-writes-and-tz-pushdown.md)
- [x] [d90772d] t02 — Expand OraclePushdownComplexFilter (OR, NOT IN, IN<=1000, UTC TIMESTAMP_TZ) and add dynamic filter extractor (tasks/t02-expanded-filter-and-dynamic-join-pushdown.md)

### Step 2: Write Formatting/Metadata Foundation & Scan Optimizer/Dynamic-Filter Core (parallel after Step 1, separate files)

- [x] [d90772d] t03 — Add cached write metadata resolution, pre-computed column plans, off-lock UnifiedVectorFormat formatting, and binary OCIDateTime binds (tasks/t03-write-cached-metadata-plans-local-format-and-datetime.md)
- [x] [d90772d] t04 — Add OracleBindData pushdown fields, unified SQL assembly, capped prefetch, dynamic join filter wiring, and fallback ExpressionExecutor (tasks/t04-scan-optimizer-sql-assembly-and-dynamic-filter-wire.md)

### Step 3: Write Commit Fusion/Async, OptimizerExtension & Parallel AS OF SCN Scans (parallel after Step 2, separate files)

- [x] [d90772d] t05 — Add selective column rebind, cross-chunk buffering, final OCI_COMMIT_ON_SUCCESS fusion, and async double-buffered write execute (tasks/t05-write-batching-commit-fusion-and-async-execute.md)
- [x] [d90772d] t06 — Implement DuckDB 2.0 OracleOptimizerExtension for static filter lifting, LIMIT, TopN, safe aggregates, and DISTINCT (tasks/t06-duckdb-optimizer-extension-limit-topn-agg-distinct.md)
- [x] [d90772d] t07 — Implement snapshot-consistent AS OF SCN parallel partition and ROWID-range scans via OracleScanLocalState and dynamic MaxThreads (tasks/t07-parallel-as-of-scn-partition-and-rowid-scans.md)

### Step 4: Public Entrypoint Plumbing & Insert Local-State Wiring (parallel after Step 3, separate files)

- [x] [d90772d] t08 — Wire cached PlanInsert column metadata and OracleInsertLocalState off-lock chunk formatting (tasks/t08-plan-insert-cached-metadata-and-local-sink.md)
- [x] [d90772d] t09 — Register OracleOptimizerExtension and wire filter_pushdown, supports_pushdown_type, and OracleInitLocal on scans (tasks/t09-wire-optimizer-dynamic-filters-and-parallel-scans.md)

- **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit`

## 6. Current State & Remaining Plan Snapshot

- Chapter state: `planned` (`status: draft`, `planning_status: complete`, `planning_quality: standard`)
- Depends on chapters: `zero-rtt-pool-catalog-and-binary-scans`
- Current task: `"write-pipeline-optimizer-and-parallel-scans:t01"`
- Completed tasks: `0/9`
- Last reviewed commit: `null`
- Next step: Begin Step 1 (`t01` and `t02` in parallel) once Chapter 1 (`zero-rtt-pool-catalog-and-binary-scans`) completes its checkpoint.
