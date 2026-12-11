---
type: Spec
flow_id: max-performance-tuning
parent_flow: max-performance-tuning
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Zero-RTT Pool Release, Atomic Debug Stats, Catalog Batching & Native Binary Async Scans"
description: "Add binary datetime and transaction-state OCI C ABI bindings, skip read-only release rollback RTTs, make debug counters lock-free atomic, batch catalog metadata and zero-RTT NOT NULL statistics, and upgrade scans to native binary OCI defines with direct execute-and-fetch and double-buffered async prefetch."
status: draft
state: completed
planning_status: complete
depends_on_chapters: []
replan_trigger: null
current_task: null
planning_quality: standard
planning_degraded_reason: null
plan_revision: 1
plan_commit: db141fb
state_revision: 1
last_reviewed_commit: 66879cd
created_at: 2026-12-11T01:56:26Z
tags: [oracle, oci, performance, catalog, binary-defines, async-prefetch]
sources:
  - id: root-spec
    resource: repo:.agents/bundles/specs/max-performance-tuning/spec.md
    title: "Root specification for maximum non-breaking performance optimization"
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
  - id: oracle-utils
    resource: repo:src/include/oracle_utils.hpp::OCIDescriptorPtr
    title: "OCI RAII handle and descriptor helpers"
  - id: conn-mgr-hdr
    resource: repo:src/include/oracle_connection_manager.hpp::OracleConnectionHandle
    title: "Connection pool handle, context, and lifecycle definitions"
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::Acquire
    title: "Connection pool checkout and release implementation"
  - id: debug-stats-hdr
    resource: repo:src/include/oracle_debug_stats.hpp::OracleDebugStatsSnapshot
    title: "Debug instrumentation counters header"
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
    title: "Schema table enumeration and catalog initialization"
  - id: table-entry-hdr
    resource: repo:src/include/oracle_table_entry.hpp::OracleTableEntry
    title: "Attached table catalog entry header"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics
    title: "Attached table column loading, scan binding, and statistics"
  - id: type-reg-hdr
    resource: repo:src/include/oracle_type_registry.hpp::OracleColumnMetadata
    title: "Oracle datatype decision and column metadata definitions"
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveMetadata
    title: "Oracle datatype registry metadata and OCI describe resolution"
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleScanState
    title: "Scan bind data and global scan state definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan define setup, cursor execution, and chunk fetch loop"
  - id: type-conv-hdr
    resource: repo:src/include/oracle_type_conversion.hpp
    title: "Oracle output conversion header"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp
    title: "OCI buffer decoding and DuckDB vector population"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteFinalize
    title: "Batched INSERT execution and commit lifecycle"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::OracleExecuteFunction
    title: "Direct DDL/DML execution entrypoint"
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

# Zero-RTT Pool Release, Atomic Debug Stats, Catalog Batching & Native Binary Async Scans

<!-- truth: start -->
- Chapter 1 delivers root requirements R1 through R5 on `main` (DuckDB `v2.0.1`, C++17), building directly on sibling spec `encoding-reliability-and-cleanup` without duplicating `OCIEnvNlsCreate`, `NLS_SORT = 'BINARY'`, `PrepareOCIStatement` (`OCIStmtPtr`), atomic `pool->stale`, `OracleDebugEnabled()`, 30s idle `OCIPing`, `SQLT_CHR`/`SQLCS_NCHAR`, `RawSlice` `BLOB` preservation, `ComputeOracleFetchBufferSize`, zero-RTT `GetScanFunction`, or `DetectOracleVersionInternal` fallback[^root-spec][^sibling-spec].
- Adds `struct OCIDateTime`, `OCI_ATTR_TRANSACTION_IN_PROGRESS = 484` (`ub4` on `OCI_HTYPE_SESSION`), `OCI_DTYPE_TIMESTAMP* = 68..70`, six lazily resolved OCI datetime/descriptor symbols (`OCIArrayDescriptorFree` guarded by `IsOCILoaded()`), and RAII `OCIDateTimeArray` while preserving ADR-001 zero compile-time/load-time OCI linkage[^oci-api-hdr][^oci-api-cpp][^oracle-utils][^adr-001].
- Eliminates read-only release `OCITransRollback` RTTs via `OracleConnectionHandle::transaction_dirty` (marked in write and `oracle_execute` paths) plus zero-RTT `OCI_ATTR_TRANSACTION_IN_PROGRESS`, and converts all 11 numeric `oracle_debug_stats` counters to lock-free `std::atomic<idx_t>`[^conn-mgr-hdr][^conn-mgr][^debug-stats][^oracle-write][^oracle-funcs].
- Collapses catalog RTTs via single-connection `InitializeMetadata()` (recording `session_user` without overwriting `ATTACH`-pinned `configured_current_schema`), single-connection `LoadPartitionMetadata()`, 256-row metadata array fetches, bulk `OracleTableEntry::CreateBulk` schema column loading in `OracleSchemaEntry::Scan()`, exact uppercase predicates, `user_*` view fast paths when `owner == session_user`, and zero-RTT `NOT NULL` `BaseStatistics` (`StatsInfo::CANNOT_HAVE_NULL_VALUES`)[^oracle-conn][^catalog-state][^schema-entry][^table-entry].
- Upgrades scans to native binary defines (`SQLT_INT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_DAT`, pure-C++ `SQLT_NUM`, pre-allocated `OCIDateTimeArray`), branchless OR-reduction `std::memcpy`, direct `ListVector::Reserve` `VECTOR` decoding with zero `Value` boxing, direct `OCIStmtExecute(iters = fetch_size)` execute-and-fetch, and double-buffered async prefetch after two full batches with clean destructor join order[^table-func-hdr][^oracle-scan][^type-conv][^streaming-tests].
<!-- truth: end -->

## 1. Specification, Context & Provenance

### 1.1 Chapter Scope & User Impact

Users running warm point lookups, bulk single-stream scans, and `ATTACH` / `SHOW TABLES` metadata discovery still pay avoidable network RTTs, mutex contention, and ASCII parse/copy overhead even after `encoding-reliability-and-cleanup` lands[^root-spec][^research-perf]:

- Every pooled read release pays an unconditional `OCITransRollback` RTT even when no DML occurred, and every fetch/write batch acquires a global mutex in `oracle_debug_stats.cpp`[^conn-mgr][^debug-stats].
- `ATTACH` performs three to four separate pool checkouts, `LoadPartitionMetadata` opens up to five connections, and `QueryWithStringBinds` fetches 64 rows instead of 256[^oracle-conn][^catalog-state]. `OracleSchemaEntry::Scan` issues `2N–4N` per-table dictionary queries, dictionary filters force `OR-EXPANSION` and `ALL_*` joins even for `session_user`, and `GetStatistics` always returns `nullptr`[^schema-entry][^table-entry].
- Scans still define numbers, dates, and timestamps as `SQLT_CHR` text and pay two OCI calls (`OCIStmtExecute(iters = 0)` plus `OCIStmtFetch2`) on the first batch[^oracle-scan]. They also box `VECTOR` elements into `vector<Value>` and block serially on SQL*Net I/O while DuckDB CPU sits idle[^type-conv].

Delivering R1 through R5 removes those bottlenecks without breaking existing contracts. All nine pinned tuning defaults, `streaming.test` fetch-count bounds, ADR-001 lazy OCI loading, ADR-002 decimal semantics, `output.SetChildCardinality`, and C++17 layout rules stay intact[^tuning-tests][^streaming-tests][^adr-001][^adr-002].

### 1.2 Prerequisite Coordination & Upstream Baseline

- Base branch and commit: `main` (`db141fb`, DuckDB `v2.0.1`, C++17), executed after `encoding-reliability-and-cleanup` lands[^sibling-spec].
- Already landed by `encoding-reliability-and-cleanup` and assumed available (not duplicated here): `OCIEnvNlsCreate(873, 873)`, `NLS_SORT = 'BINARY'`, `PrepareOCIStatement` (`OCIStmtPrepare2` + `OCIStmtRelease` + `OCIStmtPtr`), atomic `OracleConnectionPool::stale`, `OracleDebugEnabled()`, 30-second idle `OCIPing` and checkout attribute sync, `SQLT_CHR` + `SQLCS_NCHAR`, `RawSlice` trailing-`0x00` `BLOB` preservation, `ComputeOracleFetchBufferSize`, zero-RTT `OracleTableEntry::GetScanFunction`, base `PopulateOracleOutputColumn` (with `SetOracleOutputValue` retired), `DetectOracleVersionInternal` isolated fallback, and `configured_current_schema` persistence[^sibling-spec].
- Fast offline verification (zero Oracle SDK required): `make release && make lint && make test-unit`.
- Live Oracle 23ai verification: `make integration` (or `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart make integration`).

### 1.3 Owned Subsystems & Task Partitioning

| Task | Owned Files (separate per parallel step) | Primary Public Seams |
| --- | --- | --- |
| `t01` | `src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`, `src/include/oracle_utils.hpp` | `EnsureOCILoaded`, `OCIDateTime*` C ABI, `OCI_ATTR_TRANSACTION_IN_PROGRESS`, `OCIDateTimeArray`[^oci-api-hdr][^oci-api-cpp][^oracle-utils] |
| `t02` | `src/include/oracle_debug_stats.hpp`, `src/oracle_debug_stats.cpp` | `OracleDebugRecordFetch`, `OracleDebugGetCounter`, `OracleDebugResetStats`[^debug-stats-hdr][^debug-stats] |
| `t03` | `src/oracle_connection.cpp`, `src/include/oracle_catalog_state.hpp`, `src/storage/oracle_catalog.cpp` | `QueryWithStringBinds`, `OracleCatalogState::InitializeMetadata`, `LoadPartitionMetadata`, `ListObjects`, `GetObjectName`, `GetRealSchemaName`[^oracle-conn][^catalog-hdr][^catalog-state] |
| `t04` | `src/include/oracle_type_registry.hpp`, `src/oracle_type_registry.cpp` | `OracleTypeDecision::oci_type`, `OracleColumnMetadata::{oci_type,nullable}`, `ResolveMetadata`, `ResolveOciDescribe`[^type-reg-hdr][^type-reg] |
| `t05` | `src/include/oracle_connection_manager.hpp`, `src/oracle_connection_manager.cpp` | `OracleConnectionHandle::{MarkTransactionDirty,ClearTransactionDirty,~OracleConnectionHandle}`[^conn-mgr-hdr][^conn-mgr] |
| `t06` | `src/include/oracle_table_entry.hpp`, `src/storage/oracle_table_entry.cpp`, `src/storage/oracle_schema_entry.cpp`, `src/include/oracle_catalog_state.hpp`, `src/storage/oracle_catalog.cpp` | `OracleCatalog::Initialize`, `OracleSchemaEntry::Scan`, `OracleTableEntry::{CreateBulk,GetColumnMetadata,GetStatistics,GetScanFunction}` (retires unused `Connect`/`DetectOracleVersion`)[^table-entry-hdr][^table-entry][^schema-entry] |
| `t07` | `src/include/oracle_type_conversion.hpp`, `src/oracle_type_conversion.cpp` | `OracleColumnBatch`, `PopulateOracleOutputColumn`, pure-C++ `SQLT_NUM`/`SQLT_DAT`/`OCIDateTime` decoders, OR-reduction `memcpy`, direct `ListVector::Reserve`[^type-conv-hdr][^type-conv] |
| `t08` | `src/storage/oracle_write.cpp`, `src/oracle_functions.cpp` | `OracleWriteGlobalState::{ExecuteBatch,RollbackUncommitted}`, `OracleWriteFinalize`, `OracleExecuteFunction` dirty-transaction marking[^oracle-write][^oracle-funcs] |
| `t09` | `src/include/oracle_table_function.hpp`, `src/oracle_scan.cpp`, `src/include/oracle_type_conversion.hpp`, `src/oracle_type_conversion.cpp` | `OracleScanBufferSlot`, `OracleScanState`, `OracleInitGlobal`, `OracleQueryFunction` binary defines, `OCIStmtExecute(iters)`, async prefetch thread (retires transitional 10-arg `PopulateOracleOutputColumn`)[^table-func-hdr][^oracle-scan] |

## 2. Requirements, Concrete Contracts & Architecture

### 2.1 Chapter Requirements (R1–R5)

- **R1 (OCI Binary Datetime & Transaction-State C ABI — `t01`)**:
  - Declare `struct OCIDateTime;`, `OCI_DTYPE_TIMESTAMP = 68`, `OCI_DTYPE_TIMESTAMP_TZ = 69`, `OCI_DTYPE_TIMESTAMP_LTZ = 70`, and `OCI_ATTR_TRANSACTION_IN_PROGRESS = 484` in `src/include/oracle_oci_api.hpp`[^oci-api-hdr].
  - Declare and lazily resolve `OCIArrayDescriptorAlloc`, `OCIArrayDescriptorFree`, `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, `OCIDateTimeGetTimeZoneOffset`, and `OCIDateTimeConstruct` inside `EnsureOCILoaded()` in `src/oracle_oci_api.cpp`, guarding `OCIArrayDescriptorFree` with `if (!IsOCILoaded()) { return OCI_SUCCESS; }` for destructor safety and leaving `CMakeLists.txt` linked solely to `${CMAKE_DL_LIBS}` per ADR-001[^oci-api-cpp][^adr-001].
  - Add movable, non-copyable RAII `class OCIDateTimeArray` in `src/include/oracle_utils.hpp` allocating via `OCIArrayDescriptorAlloc` and releasing via `OCIArrayDescriptorFree`[^oracle-utils].
- **R2 (Zero-RTT Read-Only Connection Release — `t05`, `t08`)**:
  - Add `bool transaction_dirty = false;` with `MarkTransactionDirty() noexcept` and `ClearTransactionDirty() noexcept` on `OracleConnectionHandle`[^conn-mgr-hdr].
  - In `~OracleConnectionHandle()`, when `!unusable && !pool->stale.load(std::memory_order_acquire) && ctx->svchp && ctx->errhp`: skip `OCITransRollback` when `!transaction_dirty`, `ctx->authp != nullptr`, and local zero-RTT `OCIAttrGet(ctx->authp, OCI_HTYPE_SESSION, &tx_in_progress, &val_len, OCI_ATTR_TRANSACTION_IN_PROGRESS, ctx->errhp)` (`ub4 tx_in_progress = 1; ub4 val_len = sizeof(tx_in_progress);`) returns `OCI_SUCCESS` with `tx_in_progress == 0`; otherwise invoke `OCITransRollback` as before[^conn-mgr]. Always preserve `IsOracleContextHealthy(*ctx, false)` and `ctx->last_used` updates.
  - Call `MarkTransactionDirty()` before write/DML `OCIStmtExecute` in `OracleWriteGlobalState::ExecuteBatch()` and `OracleExecuteFunction()`, and call `ClearTransactionDirty()` after confirmed `OCITransCommit`, confirmed `OCITransRollback`, or successful `OCI_COMMIT_ON_SUCCESS` execution[^oracle-write][^oracle-funcs].
- **R3 (Lock-Free Debug Instrumentation Counters — `t02`)**:
  - Move `OracleDebugStatsSnapshot` into `src/oracle_debug_stats.cpp`'s anonymous namespace (keeping `<atomic>` out of `src/include/oracle_debug_stats.hpp`) and convert all 11 numeric counters to `std::atomic<idx_t>` using relaxed `fetch_add`, `compare_exchange_weak` max loops, and relaxed `store`/`load`[^debug-stats-hdr][^debug-stats]. Keep a narrow `std::mutex` only for `last_query` string writes, resets, and reads.
- **R4 (Catalog, Dictionary & Zero-RTT Statistics Acceleration — `t03`, `t04`, `t06`)**:
  - Raise `METADATA_FETCH_ROWS` in `src/oracle_connection.cpp` from `64` to `256` matching `OCI_ATTR_PREFETCH_ROWS = 256`[^oracle-conn].
  - Add `OracleCatalogState::InitializeMetadata()`, `GetSessionUser()`, `IsSessionUserOwner(const string &owner)`, and private `DetectOracleVersionWithConnection(OracleConnection &conn)` in `src/include/oracle_catalog_state.hpp` and `src/storage/oracle_catalog.cpp`[^catalog-hdr][^catalog-state]. `OracleCatalog::Initialize()` calls `state->InitializeMetadata()`, opening one `OracleConnection` to query `SELECT SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA'), SYS_CONTEXT('USERENV', 'SESSION_USER') FROM DUAL` (preserving `ATTACH`-pinned `configured_current_schema` and recording `session_user`) and detect Oracle version on the same connection[^schema-entry].
  - Reuse a single `OracleConnection` across all dictionary queries in `OracleCatalogState::LoadPartitionMetadata()`, skipping `subpart_key_columns` and `tab_subpartitions` queries when `subpartitioning_type` is empty or `"NONE"`[^catalog-state].
  - Emit exact `col = :1` predicates instead of `(col = :1 OR col = UPPER(:2))` whenever an identifier is already uppercase (`!ident.empty() && StringUtil::Upper(ident) == ident`), and route dictionary queries to `user_*` views (`user_objects`, `user_synonyms`, `user_part_tables`, `user_part_key_columns`, `user_subpart_key_columns`, `user_tab_partitions`, `user_tab_subpartitions`, `user_tab_columns`, `user_tables`, `user_vec_columns`, `user_sdo_geom_metadata`) strictly when `owner == session_user`[^catalog-state][^table-entry].
  - Persist `ub2 oci_type = SQLT_CHR;` on `OracleTypeDecision` and both `ub2 oci_type = SQLT_CHR;` and `bool nullable = true;` on `OracleColumnMetadata`[^type-reg-hdr][^type-reg]. Expose `OracleTableEntry::GetColumnMetadata()`, pass `oci_types` and wire `tf.statistics = OracleTableScanStatistics` in `OracleTableEntry::GetScanFunction()`, and implement zero-RTT `OracleTableEntry::GetStatistics()` returning `BaseStatistics::CreateUnknown(meta.decision.duckdb_type)` with `stats.Set(StatsInfo::CANNOT_HAVE_NULL_VALUES)` when `!meta.nullable` (`nullptr` when nullable or out of range)[^table-entry-hdr][^table-entry].
  - Add `OracleTableEntry::CreateBulk(...)` to load all schema table columns, `num_rows`, and conditional spatial/vector metadata on one `OracleConnection`, and wire `OracleSchemaEntry::Scan()` to call it[^table-entry][^schema-entry]. Fall back to `LoadTableEntryLocked` only for unresolved names such as cross-schema synonyms while keeping `unresolvable_entries` and `cache_generation` invalidation intact.
- **R5 (Native Binary OCI Defines, Zero-Copy `memcpy`, Direct `VECTOR`, Direct Execute-and-Fetch & Async Prefetch — `t07`, `t09`)**:
  - Define scan columns natively in `OracleInitGlobal`: `BIGINT` -> `SQLT_INT` (`8B`), `FLOAT` -> `SQLT_BFLOAT` (`4B`), `DOUBLE` -> `SQLT_BDOUBLE` (`8B`), Oracle `DATE` (`oci_type == SQLT_DAT`) -> `SQLT_DAT` (`7B`), `DECIMAL` -> `SQLT_NUM` (`21B`), `TIMESTAMP`/`TIMESTAMP_TZ`/`TIMESTAMP_LTZ` -> pre-allocated `OCIDateTimeArray` (`OCI_DTYPE_TIMESTAMP*`), `BLOB` -> `SQLT_BIN`, and text/`JSON`/`VECTOR`/`GEOMETRY`/`oracle_number_as = 'VARCHAR'` -> `SQLT_CHR` (preserving `SQLCS_NCHAR` + `OCI_CHARSET_AL32UTF8`). Define the dummy `SELECT 1` column as `SQLT_INT` (`8B`)[^oracle-scan][^adr-002].
  - Implement pure-C++ `SQLT_NUM` base-100 direct decoding (stack `uint8_t dec[40]`, stripping trailing `0x66` only on negative payloads where `bytes[len - 1] == 0x66`, handling zero, negative zero, `-Inf`/`+Inf` rejection, negative scale, `scale > precision`, 38-digit `hugeint_t`, half-away-from-zero rounding matching `TryDecimalStringCast`, and overflow errors) into flat `int16_t`/`int32_t`/`int64_t`/`hugeint_t` vectors[^type-conv][^adr-002].
  - Implement direct `SQLT_DAT` (7-byte excess-100 century/year, month, day, excess-1 hour/min/sec) and `OCIDateTime*` (`OCIDateTimeGetDate`, `OCIDateTimeGetTime`, and `OCIDateTimeGetTimeZoneOffset` subtraction on `SQLT_TIMESTAMP_TZ`, always passing `ctx->authp` as `hndl` so `SQLT_TIMESTAMP_LTZ` honors session `TIME_ZONE = '+00:00'`) decoding directly into flat `timestamp_t` vectors[^type-conv].
  - Compute branchless OR-reduction (`sb2 ind_mask = 0; ind_mask |= inds[r]`) per column before the `ORA-01406` check: when `ind_mask == 0`, skip per-row truncation and null checks and populate `BIGINT`/`FLOAT`/`DOUBLE` via a single `std::memcpy`; populate Oracle `VECTOR` (`LogicalTypeId::LIST`) directly via `FlatVector::GetDataMutable<list_entry_t>`, `ListVector::Reserve`, `ListVector::GetChildMutable`, and `ListVector::SetListSize` with zero `Value` boxing while preserving `output.SetChildCardinality(rows_fetched)`[^type-conv][^oracle-scan].
  - Execute Batch 1 directly via `OCIStmtExecute(ctx->svchp, gstate.stmt.get(), ctx->errhp, static_cast<ub4>(gstate.fetch_size), 0, nullptr, nullptr, OCI_DEFAULT)` and record the fetched row count via `OracleDebugRecordFetch` so `streaming.test` counts remain exact[^oracle-scan][^streaming-tests].
  - Add a double-buffered background prefetch thread (`OCI_THREADED`) on `OracleScanState` activating after two full batches (`full_batches >= 2`). Own a dedicated `OCIHandlePtr<OCIError> worker_err`, a main-thread `bool prefetch_pending = false` flag (separate from mutex-guarded `prefetch_in_flight`), and alternating `std::array<OracleScanBufferSlot, 2> slots` redefined on the main thread via preserved `OCIDefine*` handles. Reset per-buffer status fields before each fetch, catch worker exceptions into `has_error`/`error_message`, and join the thread first in `~OracleScanState()` before `stmt`, `slots`, `worker_err`, and `conn_handle` teardown[^table-func-hdr][^oracle-scan].

### 2.2 Public Type, Signature & Integration Contracts

- **OCI C ABI (`src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`)**:
  ```cpp
  struct OCIDateTime;

  constexpr ub4 OCI_DTYPE_TIMESTAMP = 68;
  constexpr ub4 OCI_DTYPE_TIMESTAMP_TZ = 69;
  constexpr ub4 OCI_DTYPE_TIMESTAMP_LTZ = 70;
  constexpr ub4 OCI_ATTR_TRANSACTION_IN_PROGRESS = 484;

  sword OCIArrayDescriptorAlloc(const dvoid *parenth, dvoid **descpp, const ub4 type, ub4 array_size,
                                const size_t xtramem_sz, dvoid **usrmempp);
  sword OCIArrayDescriptorFree(dvoid **descp, const ub4 type);
  sword OCIDateTimeGetDate(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, sb2 *year, ub1 *month, ub1 *day);
  sword OCIDateTimeGetTime(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, ub1 *hour, ub1 *min, ub1 *sec,
                           ub4 *fsec);
  sword OCIDateTimeGetTimeZoneOffset(dvoid *hndl, OCIError *err, const OCIDateTime *datetime, sb1 *hour, sb1 *min);
  sword OCIDateTimeConstruct(dvoid *hndl, OCIError *err, OCIDateTime *datetime, sb2 year, ub1 month, ub1 day, ub1 hour,
                             ub1 min, ub1 sec, ub4 fsec, const OraText *timezone, size_t timezone_length);
  ```
- **RAII Descriptor Array (`src/include/oracle_utils.hpp`)**:
  ```cpp
  class OCIDateTimeArray {
  public:
      OCIDateTimeArray() = default;
      OCIDateTimeArray(OCIEnv *envhp, OCIError *errhp, ub4 descriptor_type, idx_t count);
      OCIDateTimeArray(const OCIDateTimeArray &) = delete;
      OCIDateTimeArray &operator=(const OCIDateTimeArray &) = delete;
      OCIDateTimeArray(OCIDateTimeArray &&other) noexcept;
      OCIDateTimeArray &operator=(OCIDateTimeArray &&other) noexcept;
      ~OCIDateTimeArray() noexcept;

      void Allocate(OCIEnv *envhp, OCIError *errhp, ub4 descriptor_type, idx_t count);
      void Reset() noexcept;
      OCIDateTime **Data() noexcept;
      const OCIDateTime *const *Data() const noexcept;
      OCIDateTime *operator[](idx_t index) const noexcept;
      idx_t Size() const noexcept;
      bool Empty() const noexcept;

  private:
      std::vector<OCIDateTime *> descriptors;
      ub4 dtype = 0;
  };
  ```
- **Connection Dirty Flag & Catalog Metadata Contracts**:
  - `OracleConnectionHandle` (`src/include/oracle_connection_manager.hpp`): `void MarkTransactionDirty() noexcept;` and `void ClearTransactionDirty() noexcept;` backed by `bool transaction_dirty = false;`.
  - `OracleCatalogState` (`src/include/oracle_catalog_state.hpp`): `void InitializeMetadata();`, `string GetSessionUser() const;`, `bool IsSessionUserOwner(const string &owner) const;`, private `void DetectOracleVersionWithConnection(OracleConnection &conn);`, private `string session_user;`.
  - `OracleTypeDecision` / `OracleColumnMetadata` (`src/include/oracle_type_registry.hpp`): add `ub2 oci_type = SQLT_CHR;` on both and `bool nullable = true;` on `OracleColumnMetadata`.
  - `OracleTableEntry` (`src/include/oracle_table_entry.hpp`): add `const vector<OracleColumnMetadata> &GetColumnMetadata() const;` and `static vector<unique_ptr<OracleTableEntry>> CreateBulk(Catalog &catalog, SchemaCatalogEntry &schema, const string &oracle_schema, const vector<string> &object_names, shared_ptr<OracleCatalogState> state, case_insensitive_set_t &unresolvable_entries);`.
- **Binary Column Conversion & Async Scan State Contracts**:
  - `OracleColumnBatch` (`src/include/oracle_type_conversion.hpp`): carries `row_count`, `define_type`, `data`, `element_size`, `datetime_ptrs`, `session`, `errhp`, `indicators`, `return_lens`, `all_valid`, `target_type`, `column_name`, `oracle_type`; consumed by `PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, const OracleColumnBatch &batch);`.
  - `OracleScanBufferSlot` and `OracleScanState` (`src/include/oracle_table_function.hpp`): strict RAII member declaration order `conn_handle` -> `worker_err` -> `slots[2]` -> `stmt` -> `prefetch_mutex`/`prefetch_cv`/`prefetch_thread`, with `~OracleScanState()` joining `prefetch_thread` before member destruction.
- **C++17 Code Organization**: Every touched header and source follows `AGENTS.md` and `.agents/skills/cpp-code/SKILL.md`. Order classes `public:` -> `protected:` -> `private:`, place methods before data members while preserving RAII teardown order, include the own header first, confine TU-private helpers to `namespace { ... }`, match header declaration order, and pass `clang-format` and `clang-tidy`.

### 2.3 Non-Goals

- Write-pipeline batching, `PlanInsert` cached metadata wiring, `OCIDateTime` write binds, `OCI_COMMIT_ON_SUCCESS` fusion, and async multi-batch writes (owned by Chapter 2 `write-pipeline-optimizer-and-parallel-scans`, which builds on `t01` `OCIDateTimeArray`, `t06` `GetColumnMetadata()`, and `t08` dirty-transaction hooks).
- DuckDB 2.0 `OptimizerExtension` (`LIMIT`, `TopN`, aggregates, `DISTINCT`), expanded `OraclePushdownComplexFilter` (`OR`, `NOT IN`, `IN <= 1000`, `TIMESTAMP_TZ`, dynamic HashJoin bounds), and parallel `AS OF SCN` scans (`OracleInitLocal`, `MaxThreads() > 1`) (owned by Chapter 2).
- Dedicated regression test expansion, `scripts/benchmark_oracle.sh`, and OKF knowledge chapter updates (owned by Chapter 3 `perf-benchmarks-fidelity-and-docs`).
- Changing any pinned tuning setting default in `test/unit_tests/oracle/test_tuning_settings.test` or duplicating any fix from `encoding-reliability-and-cleanup`[^tuning-tests][^sibling-spec].

### 2.4 Failure Modes & Edge-Case Invariants

| Failure Mode | Trigger | Required Safeguard |
| --- | --- | --- |
| Stack corruption on `OCI_ATTR_TRANSACTION_IN_PROGRESS` | Passing 1-byte `bool` instead of 4-byte `ub4` to `OCIAttrGet` | Pass `ub4 tx_in_progress = 1; ub4 val_len = sizeof(tx_in_progress);` on `OCI_HTYPE_SESSION`; on `!ctx->authp`, `attr_rc != OCI_SUCCESS`, or `tx_in_progress != 0`, fall back to `OCITransRollback` |
| Worker `std::terminate()` or `OCIError`/`OCISession` data race in async prefetch | Sharing `ctx->errhp` or `ctx->authp` across threads, reading `prefetch_in_flight` unlocked, or destroying `stmt`/`slots`/`conn_handle` while worker runs | Allocate dedicated `OCIHandlePtr<OCIError> worker_err`; track unconsumed prefetch ownership via main-thread `prefetch_pending` while guarding `prefetch_in_flight` under `prefetch_mutex`; decode any `OCIDateTime` columns from the current buffer before launching background `OCIStmtFetch2` for the next buffer; reset buffer status fields and catch all worker errors into the active `OracleScanBufferSlot` without throwing; join `prefetch_thread` first in `~OracleScanState()` before `stmt`, `slots`, `worker_err`, and `conn_handle` destroy in reverse order |
| `OCIArrayDescriptorFree` crash on partial allocation or unloaded OCI | Freeing uninitialized pointers or invoking `EnsureOCILoaded()` in a destructor | Clear `descriptors` if `OCIArrayDescriptorAlloc` fails; guard `OCIArrayDescriptorFree` with `if (!IsOCILoaded()) { return OCI_SUCCESS; }` |
| `SQLT_NUM` decode bug on 21-byte negatives, negative zero, or `scale > precision` | Unconditionally dropping byte 20 on 21-byte negatives or overflowing 128-bit accumulator before fractional shift | Strip trailing `0x66` only when `bytes[len - 1] == 0x66`; decode base-100 bytes into stack `uint8_t dec[40]`, apply half-away-from-zero rounding and `10^width` limit checks before storing into `int16_t`/`int32_t`/`int64_t`/`hugeint_t`; keep `oracle_number_as = 'VARCHAR'` on `SQLT_CHR` |
| `TIMESTAMP_LTZ` / `TIMESTAMP_TZ` timezone drift under non-UTC host `TZ` | Passing `ctx->envhp` instead of `ctx->authp`, or omitting offset subtraction on `SQLT_TIMESTAMP_TZ` | Pass `ctx->authp` as `hndl` to `OCIDateTimeGetDate`/`GetTime`/`GetTimeZoneOffset`, subtract `(tz_hour * 3600 + tz_min * 60) * Interval::MICROS_PER_SEC` with overflow check on `SQLT_TIMESTAMP_TZ`, and omit offset adjustment on `SQLT_TIMESTAMP` and `SQLT_TIMESTAMP_LTZ` |
| `user_*` query returning wrong schema under `ATTACH ... (current_schema 'OTHER')` | Comparing `owner == current_schema` instead of `owner == session_user` | Record `SYS_CONTEXT('USERENV', 'SESSION_USER')` into `session_user` in `InitializeMetadata()` and select `user_*` views only when `owner == session_user` |
| `streaming.test` `fetch_calls >= 4` or `scan_buffer_bytes > 0` regression | Forgetting `OracleDebugRecordFetch` on initial `OCIStmtExecute(iters = fetch_size)` or omitting byte count of `OCIDateTimeArray` / dummy defines | Call `OracleDebugRecordFetch(rows_fetched)` on the initial `OCIStmtExecute(iters)` batch and every consumed prefetch batch; include all defined byte and descriptor-pointer buffers in `OracleDebugRecordScanBufferBytes` |
| `ListVector` dangling child pointer after `Reserve` | Caching `FlatVector::GetDataMutable` on the list child vector before `ListVector::Reserve` grows capacity | Re-acquire `FlatVector::GetDataMutable<ElemT>(ListVector::GetChildMutable(output_vector))` after every `ListVector::Reserve` growth and call `ListVector::SetListSize` after the row loop |

### 2.5 Alternatives Considered

| Option | Interface shape | Depth | Locality | Adapter count | Trade-off / why chosen or rejected |
| --- | --- | --- | --- | --- | --- |
| **(Recommended) Option 1: Direct OCI binary defines + `OracleColumnBatch` + preserved-handle `OCIDefineByPos` double buffering** | Add 6 lazy `OCIDateTime`/`OCIArrayDescriptor` symbols in `repo:src/include/oracle_oci_api.hpp` and `OCIDateTimeArray` in `repo:src/include/oracle_utils.hpp::OCIDescriptorPtr`, pass `OracleColumnBatch` into `PopulateOracleOutputColumn` (`repo:src/include/oracle_type_conversion.hpp`), and redefine preserved `OCIDefine*` handles across `slots[2]` inside `repo:src/oracle_scan.cpp::OracleInitGlobal` | High — each responsibility (OCI ABI, pool release, catalog bulk load, binary decode, async double buffer) sits inside its single owning module | High — zero third-party deps, zero extra copy staging buffers for async fetch, and clean file separation across all 9 tasks | `3` cohesive seams (`oracle_oci_api`/`oracle_utils`, `OracleCatalogState`/`OracleTableEntry`, `OracleScanState`/`OracleColumnBatch`) | Chosen: eliminates server ASCII formatting, client string parsing, extra RTTs, and serial SQL*Net stalls while preserving ADR-001, ADR-002, and `streaming.test` |
| **Option 2: Single-buffer async prefetch copying into intermediate `vector<DataChunk>` queue** | Keep `OCIDefineByPos` pinned to one buffer in `repo:src/oracle_scan.cpp::OracleInitGlobal`, run `PopulateOracleOutputColumn` on the background thread into heap-allocated DuckDB `DataChunk`s, and pop chunks in `OracleQueryFunction` | Medium — hides network latency, but moves DuckDB `Vector` / `ClientContext` calls (`GEOMETRY` casts, `StringVector` arena allocations) onto a worker thread | Low — `ClientContext` is not thread-safe for concurrent `GEOMETRY` cast/type lookup, forces extra `DataChunk` lifecycle management, and duplicates error-propagation paths | `4` adapters (worker chunk allocator, thread-safe conversion subset, queue, scan consumer) | Rejected: unsafe for `ClientContext`-dependent conversions (`GEOMETRY`), adds extra allocation overhead, and complicates early teardown on `LIMIT` |
| **Option 3: Fetch `DECIMAL` as `SQLT_CHR` and `TIMESTAMP` as `SQLT_STR` while only binarizing `INT`/`FLOAT`/`DOUBLE`** | Keep `SQLT_CHR` for `DECIMAL`/`DATE`/`TIMESTAMP` in `repo:src/oracle_scan.cpp::OracleInitGlobal` and `repo:src/oracle_type_conversion.cpp` | Low — avoids writing `SQLT_NUM`, `SQLT_DAT`, and `OCIDateTimeArray` code | High — smaller diff in `oracle_type_conversion.cpp`, but leaves the two most common enterprise Oracle column families (`NUMBER(p,s)` and `DATE`/`TIMESTAMP`) paying server `TO_CHAR`, wire bloat, and client decimal/timestamp string parsing | `2` partial binary paths | Rejected: Oracle schemas are dominated by `NUMBER` and `DATE`/`TIMESTAMP` columns; keeping them on ASCII text forfeits over half of the scan throughput gain |

## 3. Documentation & OKF Knowledge Plan

- `[0/0 files documented]` No documentation or OKF knowledge files are edited in Chapter 1; Chapter 3 (`perf-benchmarks-fidelity-and-docs`) synchronizes `.agents/bundles/knowledge/architecture/oracle-oci-subsystem.md`, `architecture/duckdb-extension-architecture.md`, `patterns/oci-batch-operations.md`, and `decisions/adr-001-in-tree-oci-c-abi-lazy-loading.md` once Chapters 1 and 2 pass live integration verification[^root-spec].

## 4. Requirement-to-Task Traceability Matrix

| Requirement | Owning Task | Verification Strategy | Canonical Test / Check |
| --- | --- | --- | --- |
| R1 (`struct OCIDateTime`, 4 constants, 6 lazy symbols, `OCIDateTimeArray`) | `"zero-rtt-pool-catalog-and-binary-scans:t01"` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R3 (11 numeric `oracle_debug_stats` counters converted to lock-free `std::atomic<idx_t>`) | `"zero-rtt-pool-catalog-and-binary-scans:t02"` | `characterization` | `make release && make lint && make test-unit` |
| R4 (256-row `QueryWithStringBinds`, single-connection `InitializeMetadata` & `LoadPartitionMetadata`, `session_user`, uppercase + `user_*` queries) | `"zero-rtt-pool-catalog-and-binary-scans:t03"` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R4, R5 (`OracleTypeDecision::oci_type`, `OracleColumnMetadata::{oci_type,nullable}`) | `"zero-rtt-pool-catalog-and-binary-scans:t04"` | `characterization` | `make release && make lint && make test-unit` |
| R2 (`OracleConnectionHandle::transaction_dirty` + zero-RTT `OCI_ATTR_TRANSACTION_IN_PROGRESS` skip in `~OracleConnectionHandle`) | `"zero-rtt-pool-catalog-and-binary-scans:t05"` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R4 (`OracleCatalog::Initialize`, bulk `CreateBulk` schema scan, zero-RTT `GetStatistics`, `oci_types` in `GetScanFunction`, `user_*`/uppercase table metadata) | `"zero-rtt-pool-catalog-and-binary-scans:t06"` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R5 (`OracleColumnBatch`, pure-C++ `SQLT_NUM`/`SQLT_DAT`/`OCIDateTime` decoders, OR-reduction `memcpy`, direct `ListVector::Reserve` `VECTOR` decode) | `"zero-rtt-pool-catalog-and-binary-scans:t07"` | `behavior_tdd` | `make release && make lint && make test-unit` |
| R2 (`MarkTransactionDirty`/`ClearTransactionDirty` calls in `OracleWriteGlobalState` and `OracleExecuteFunction`) | `"zero-rtt-pool-catalog-and-binary-scans:t08"` | `regression_tdd` | `make release && make lint && make test-unit` |
| R5 (native binary defines in `OracleInitGlobal`, `OCIStmtExecute(iters = fetch_size)`, double-buffered async prefetch thread + clean teardown) | `"zero-rtt-pool-catalog-and-binary-scans:t09"` | `behavior_tdd` | `make release && make lint && make test-unit`; live check via `make integration` |

## 5. Implementation Plan

### Step 1: OCI ABI, Atomic Stats, Catalog State & Type Metadata Foundations (parallel, separate files)

- [x] [d90772d] t01 — Declare and lazily resolve binary datetime and transaction-state OCI C ABI symbols and add RAII `OCIDateTimeArray` (tasks/t01-oci-datetime-tx-abi-and-raii.md)
- [x] [d90772d] t02 — Convert numeric `oracle_debug_stats` counters to lock-free `std::atomic<idx_t>` (tasks/t02-lock-free-atomic-debug-stats.md)
- [x] [d90772d] t03 — Raise metadata fetch to 256 rows and optimize `OracleCatalogState` single-connection init, partition reuse, and uppercase/`user_*` queries (tasks/t03-catalog-init-partition-and-user-views.md)
- [x] [d90772d] t04 — Persist Oracle wire `oci_type` and `nullable` metadata on `OracleTypeDecision` and `OracleColumnMetadata` (tasks/t04-type-registry-oci-type-and-nullable.md)

### Step 2: Zero-RTT Release, Bulk Schema Scan/Statistics & Binary Column Decoders (parallel after Step 1, separate files)

- [x] [d90772d] t05 — Skip read-only `OCITransRollback` RTT via `transaction_dirty` and zero-RTT `OCI_ATTR_TRANSACTION_IN_PROGRESS` (tasks/t05-zero-rtt-readonly-connection-release.md)
- [x] [d90772d] t06 — Wire `InitializeMetadata`, bulk schema `CreateBulk` scan, zero-RTT `NOT NULL` `GetStatistics`, and `oci_types` scan bind propagation (tasks/t06-bulk-schema-scan-and-zero-rtt-stats.md)
- [x] [d90772d] t07 — Implement pure-C++ `SQLT_NUM`, `SQLT_DAT`, `OCIDateTime`, OR-reduction `memcpy`, and direct `ListVector::Reserve` `VECTOR` column decoders (tasks/t07-binary-column-decoders-and-direct-vector.md)

### Step 3: Dirty-Transaction Write/Execute Hooks & Native Binary Async Scan Engine (parallel after Step 2, separate files)

- [x] [d90772d] t08 — Mark write and `oracle_execute` connections dirty before DML execution and clear after confirmed commit or rollback (tasks/t08-mark-write-and-execute-tx-dirty.md)
- [x] [d90772d] t09 — Switch scan defines to native binary OCI types, execute initial fetch via `OCIStmtExecute(iters = fetch_size)`, and add double-buffered async prefetch thread (tasks/t09-binary-scan-defines-and-async-prefetch.md)

- **Chapter Recovery Checkpoint**: `make release && make lint && make test-unit` (plus `SKIP_BUILD=1 ORACLE_IMAGE=gvenzl/oracle-free:23-slim-faststart make integration` when a container runtime is available).

## 6. Current State & Remaining Plan Snapshot

- Chapter state: `planned` (`status: draft`, `planning_status: complete`, `planning_quality: standard`)
- Depends on chapters: none (runs after prerequisite flow `encoding-reliability-and-cleanup`)
- Current task: `"zero-rtt-pool-catalog-and-binary-scans:t01"`
- Execution order: Step 1 (`t01`, `t02`, `t03`, `t04` in parallel) -> Step 2 (`t05`, `t06`, `t07` in parallel) -> Step 3 (`t08`, `t09` in parallel)
- Completed tasks: `0/9`
- Last reviewed commit: `null`
- Next step: Begin Step 1 (`t01`–`t04`) after root spec approval and `encoding-reliability-and-cleanup` completion.
