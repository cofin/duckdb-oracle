---
type: Architecture
title: DuckDB Extension Architecture & Subsystems
description: Extension loading lifecycle, catalog integration, storage extension registration, optimizer pushdown, parallel scans, and secret management in DuckDB v2.0.1.
x-scope: architecture
x-domain: duckdb
status: stable
tags: [duckdb, extension-api, catalog, storage-extension, optimizer-extension, parallel-scan, secret-manager]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T19:45:00Z
    commit: 66879cd
sources:
  - id: ext-entry
    resource: repo:src/oracle_extension.cpp::LoadInternal
    title: Extension entrypoint, function registration, and extension options hook
  - id: ext-options
    resource: repo:src/oracle_settings.cpp::RegisterOracleExtensionOptions
    title: Extension options, storage extension, and optimizer extension registration
  - id: optimizer-ext
    resource: repo:src/oracle_optimizer.cpp::RegisterOracleOptimizerExtension
    title: OptimizerExtension filter lifting and LIMIT/TopN/AGGREGATE/DISTINCT rewrites
  - id: storage-ext
    resource: repo:src/storage/oracle_storage_extension.cpp::OracleAttach
    title: Per-ATTACH OracleCatalogState creation and transaction manager registration
  - id: catalog-state
    resource: repo:src/storage/oracle_catalog.cpp::OracleCatalogState::InitializeMetadata
    title: Single-connection ATTACH metadata initialization, user_* routing, and partition loading
  - id: schema-entry
    resource: repo:src/storage/oracle_schema_entry.cpp::OracleCatalog
    title: Direct Catalog and SchemaCatalogEntry inheritance, bulk scan hydration, and PlanInsert
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: Zero-RTT scan binding from cached OracleColumnMetadata and pushdown wiring
  - id: table-stats
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetStatistics
    title: Zero-RTT column nullability statistics for NOT NULL Oracle columns
  - id: parallel-scan
    resource: repo:src/oracle_scan.cpp::OracleInitLocal
    title: Snapshot-consistent parallel AS OF SCN partition and ROWID-range scans
  - id: secret-mgr
    resource: repo:src/oracle_secret.cpp::CreateOracleSecretFromConfig
    title: DuckDB SecretManager TYPE oracle credential parsing and redaction
---

# DuckDB Extension Architecture & Subsystems

<!-- truth: start -->
- `duckdb-oracle` `v0.3.3` targets DuckDB `v2.0.1` via `DUCKDB_CPP_EXTENSION_ENTRY(oracle, loader)` and `extension_config.cmake` (`duckdb_extension_load` plus `duckdb_extension_statically_link`), linking only `${CMAKE_DL_LIBS}` with zero OCI SDK dependency[^ext-entry].
- `RegisterOracleExtensionOptions` registers extension settings, `StorageExtension::Register(config, "oracle", ...)`, and `RegisterOracleOptimizerExtension(config)` (`src/oracle_optimizer.cpp`)[^ext-options][^optimizer-ext].
- `OracleOptimizePlan` lifts residual static `LogicalGet::table_filters` back into `LogicalFilter` and rewrites `LogicalLimit`, safe `LogicalTopN`, exact `LogicalAggregate` (`COUNT(*)`, `COUNT(col)`, `MIN`, `MAX`), and `LogicalDistinct` over direct Oracle scans (`!direct_from_sql.empty()`)[^optimizer-ext].
- `OracleAttach` allocates an isolated `OracleCatalogState` per `ATTACH`. `InitializeMetadata()` resolves `CURRENT_SCHEMA`, `SESSION_USER`, and Oracle version on one connection, enabling `session_user`-gated `user_*` dictionary views and exact uppercase predicates[^storage-ext][^catalog-state].
- `OracleSchemaEntry::Scan()` hydrates all schema tables in bulk (`OracleTableEntry::CreateBulk`). `OracleTableEntry::GetScanFunction()` binds scans from cached `OracleColumnMetadata` with zero `OCI_DESCRIBE_ONLY` round-trips, and `GetStatistics()` reports `StatsInfo::CANNOT_HAVE_NULL_VALUES` when `nullable == false`[^schema-entry][^table-entry][^table-stats].
- `OracleInitLocal` and `OracleScanState::MaxThreads()` execute snapshot-consistent parallel `AS OF SCN` partition and `ROWID`-range scans when `estimated_rows >= 100000` and `connection_limit >= 2`, capped at `MinValue<idx_t>(connection_limit, 8)` workers[^parallel-scan].
<!-- truth: end -->

DuckDB extensions extend the database engine with custom storage backends, optimizer rules, table functions, scalar functions, and secrets without modifying upstream DuckDB binaries[^ext-entry].

```
+-----------------------------------------------------------------------------------+
| DuckDB Core Engine (v2.0.1) / duckdb-oracle (v0.3.3)                              |
+-----------------------------------------------------------------------------------+
       |                                       |
       v (LoadInternal)                        v (RegisterOracleFunctions)
+-------------------------------+      +--------------------------------------------+
| Options & Extension Hooks     |      | Table, Scalar & Secret Functions           |
| - StorageExtension ("oracle") |      | - SecretManager (`TYPE oracle`)            |
| - RegisterOracleOptimizerExt  |      | - oracle_scan (filter + parallel scans)    |
| - 15 oracle_* settings        |      | - oracle_query / oracle_execute            |
+-------------------------------+      +--------------------------------------------+
       |                                       |
       v (OracleAttach)                        v (OracleOptimizePlan)
+-------------------------------+      +--------------------------------------------+
| Catalog Subsystem             |      | Optimizer & Parallel Scan Execution        |
| - OracleCatalog               |      | - Lift static table_filters                |
|   +---> OracleCatalogState    |      | - Push LIMIT / TopN / AGG / DISTINCT       |
|   +---> OracleSchemaEntry     |      | - Extract dynamic HashJoin filters         |
|           +---> OracleTable   |      | - Parallel AS OF SCN (partition / ROWID)   |
|                   +-> GetScan |      +--------------------------------------------+
|                   +-> GetStats|
|   +---> PlanInsert            |
+-------------------------------+
```

## 1. Extension Loading Lifecycle & Build Registration

When DuckDB executes `LOAD oracle;`, it calls the entrypoint defined by `DUCKDB_CPP_EXTENSION_ENTRY(oracle, loader)` in `src/oracle_extension.cpp`[^ext-entry]:

```cpp
DUCKDB_CPP_EXTENSION_ENTRY(oracle, loader) {
    duckdb::LoadInternal(loader);
}
```

- **Version Lockstep**: `DUCKDB_CPP_EXTENSION_ENTRY` exports `oracle_duckdb_cpp_init(ExtensionLoader &)` and `oracle_version()` matching DuckDB `v2.0.1` (`duckdb-oracle` `v0.3.3`)[^ext-entry].
- **`LoadInternal(ExtensionLoader &loader)`**: Calls `RegisterOracleFunctions(loader)` (secret type, `oracle_scan`, `oracle_query`, `oracle_execute`, cache/debug scalar functions) and `RegisterOracleExtensionOptions(config)`[^ext-entry][^ext-options].
- **Extension Hooks (`src/oracle_settings.cpp`)**: `RegisterOracleExtensionOptions(DBConfig &)` registers all `oracle_*` settings, calls `StorageExtension::Register(config, "oracle", CreateOracleStorageExtension())`, and calls `RegisterOracleOptimizerExtension(config)`[^ext-options][^optimizer-ext].
- **Dual CMake Registration (`extension_config.cmake`)**: DuckDB `v2.0.1` builds invoke both `duckdb_extension_load(oracle)` and `duckdb_extension_statically_link(oracle)` so static binaries link `oracle_extension` and receive `-DEXT_VERSION_ORACLE="..."`.
- **Zero-SDK Load Contract (`CMakeLists.txt`)**: Neither `oracle_extension` nor `oracle_loadable_extension` links against `libclntsh` at build time (only `${CMAKE_DL_LIBS}`). `LOAD oracle;` succeeds without Oracle Instant Client installed.

## 2. Optimizer Extension (`src/oracle_optimizer.cpp`)

`RegisterOracleOptimizerExtension(DBConfig &)` installs `OracleOptimizePlan` into DuckDB's `OptimizerExtension` pipeline[^optimizer-ext]:

- **Residual Static Filter Lifting**: `LiftStaticTableFilters` inspects `LogicalGet::table_filters` on Oracle scans and lifts static predicates back into a `LogicalFilter` above the scan while leaving `dynamic_filters` intact for runtime extraction[^optimizer-ext].
- **Direct Scan Eligibility**: Operator rewrites run only on direct Oracle table scans (`!bind.direct_from_sql.empty()` with `bind.settings.enable_pushdown`, no duplicate column names, no remaining `table_filters`, and excluding raw `oracle_query`)[^optimizer-ext].
- **Rewritten Logical Operators**:
  - `LogicalLimit`: Pushes constant `LIMIT`/`OFFSET` into `OFFSET m ROWS FETCH NEXT n ROWS ONLY` on Oracle and caps `OCI_ATTR_PREFETCH_ROWS`, skipping scans beneath volatile or throwing projections[^optimizer-ext].
  - Safe `LogicalTopN`: Pushes `ORDER BY` columns with explicit `NULLS FIRST`/`NULLS LAST` (under `NLS_SORT = 'BINARY'`) alongside `OFFSET`/`FETCH NEXT`, excluding `SQLCS_NCHAR` (`NVARCHAR2`) ordering columns and volatile or throwing projections[^optimizer-ext].
  - Exact `LogicalAggregate`: Rewrites ungrouped and grouped `COUNT(*)`, `COUNT(col)`, `MIN(col)`, and `MAX(col)` directly onto the Oracle scan (excluding `SQLCS_NCHAR` on `MIN`/`MAX`) and rewires parent column bindings via `CorrelatedColumnBindingReplacer`[^optimizer-ext].
  - `LogicalDistinct`: Emits `SELECT DISTINCT` when distinct targets match all emitted pushdown-eligible columns[^optimizer-ext].

## 3. Storage Extension & Per-ATTACH Catalog Hierarchy

DuckDB attaches Oracle databases via `ATTACH '' AS ora (TYPE oracle, ...)` through `OracleAttach` (`src/storage/oracle_storage_extension.cpp`)[^storage-ext].

- **`OracleAttach` & Transaction Manager**: Allocates an isolated `make_shared_ptr<OracleCatalogState>` per `ATTACH`, applies per-attach options via `ApplyOptions`, registers the alias, and pairs it with `OracleTransactionManager`[^storage-ext].
- **`OracleCatalogState` (`src/storage/oracle_catalog.cpp`)**[^catalog-state]:
  - **`InitializeMetadata()`**: Runs once on `ATTACH` using a single pooled connection outside `OracleCatalogState::lock` to query `SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA')`, `SYS_CONTEXT('USERENV', 'SESSION_USER')`, and Oracle version detection (`ProbeOracleVersionWithConnection`)[^catalog-state].
  - **`user_*` View Routing & Uppercase Predicates**: When `IsSessionUserOwner(schema)` holds, metadata queries target `user_objects`, `user_tables`, `user_tab_columns`, `user_part_tables`, and `user_part_key_columns` instead of `all_*` views. `BuildOracleIdentifierPredicate` emits exact `col = :1` predicates for uppercase identifiers to preserve dictionary index scans[^catalog-state].
  - **Single-Connection `LoadPartitionMetadata()`**: Reuses one `OracleConnection` across partition table, partition key, partition name, and subpartition queries without extra pool checkouts[^catalog-state].
  - **Cache Generation & Pointer Stability**: `ClearCaches()` increments an atomic `cache_generation` counter. `OracleCatalog` and `OracleSchemaEntry` retire evicted entries into `retired_schemas`/`retired_tables` so in-flight pointers remain valid[^catalog-state][^schema-entry].
  - **Local Synonym Filtering & Attach Overrides**: `ListObjects` enumerates only local (`db_link IS NULL`) synonyms targeting tables, views, or materialized views. `attach_overridden_keys` preserves `ATTACH` options unless overridden by `SettingScope::LOCAL`.
- **`OracleCatalog` & `OracleSchemaEntry` (`src/storage/oracle_schema_entry.cpp`)**[^schema-entry]:
  - Both inherit directly from `duckdb::Catalog` and `duckdb::SchemaCatalogEntry` (`info.internal = false`, never `DuckCatalog`), exposing Oracle schemas and tables in `duckdb_schemas`, `duckdb_tables`, `duckdb_columns`, and `information_schema.*`[^schema-entry].
  - **Bulk Schema Scan Hydration**: `OracleSchemaEntry::Scan()` calls `OracleTableEntry::CreateBulk()` to hydrate all missing tables in a schema via one `user_tab_columns`/`all_tab_columns` round-trip instead of $N$ per-table metadata queries[^schema-entry].
  - **`PlanInsert`**: Passes resolved `oracle_table.GetSchemaName()`, `oracle_table.GetTableName()`, and cached `oracle_table.GetColumnMetadata()` into `PhysicalOracleInsert`[^schema-entry].
- **`OracleTableEntry` (`src/storage/oracle_table_entry.cpp`)**[^table-entry][^table-stats]:
  - **Zero-RTT `GetScanFunction()`**: Builds `OracleBindData` directly from cached `OracleColumnMetadata` without issuing `OCI_DESCRIBE_ONLY`. It wires `projection_pushdown = true`, `filter_pushdown = true`, `filter_prune = false`, `supports_pushdown_type = OracleSupportsPushdownType`, `TableFunctionInitialization::INITIALIZE_ON_EXECUTE`, `pushdown_complex_filter = OraclePushdownComplexFilter`, `statistics = OracleTableScanStatistics`, `OracleInitLocal`, and optimizer callbacks (`get_bind_info`, `get_table_entry`, `cardinality`, `to_string`)[^table-entry].
  - **Zero-RTT `GetStatistics()`**: Returns `BaseStatistics` marked with `StatsInfo::CANNOT_HAVE_NULL_VALUES` when `column_metadata[column_id].nullable == false`, avoiding any Oracle round-trip[^table-stats].

## 4. Parallel Snapshot-Consistent Scans (`OracleInitLocal` & `MaxThreads`)

`OracleInitGlobal`, `OracleInitLocal`, and `OracleScanState::MaxThreads()` (`src/oracle_scan.cpp`) coordinate parallel `AS OF SCN` scans across multiple pooled connections[^parallel-scan]:

- **Eligibility & Worker Cap**: Parallel planning activates on direct base-table scans with `estimated_rows >= 100000` (`PARALLEL_SCAN_MIN_ROWS`) and `connection_limit >= 2`. Worker count is capped at `MinValue<idx_t>(connection_limit, 8)` (`PARALLEL_SCAN_MAX_WORKERS`) and limited by available splits[^parallel-scan].
- **Snapshot SCN Acquisition**: `TryPlanParallelSplits` reads a consistent snapshot SCN via `SELECT CURRENT_SCN FROM V$DATABASE` (fallback `DBMS_FLASHBACK.GET_SYSTEM_CHANGE_NUMBER`) and probes `AS OF SCN <scn> WHERE 1 = 0` before enumerating partitions or extents. Single-use SCN/ROWID split statements release with `OCI_STRLS_CACHE_DELETE` so they do not evict reusable entries from the session statement cache[^parallel-scan].
- **Split Strategies**:
  - **Partitioned Tables**: Loads partition metadata via `LoadPartitionMetadataWithConnection` on the planning connection after capturing `CURRENT_SCN`, emitting one `PARTITION ("P") AS OF SCN <scn>` split per partition when at least two partitions exist[^parallel-scan].
  - **Non-Partitioned Tables**: Queries `DBA_EXTENTS` joined with `USER_OBJECTS` (for `session_user`) or `ALL_OBJECTS` (for other owners) because `USER_EXTENTS` omits `RELATIVE_FNO` and `BLOCK_ID`, merges contiguous block runs, and synthesizes `ROWID` ranges via `DBMS_ROWID.ROWID_CREATE` over `AS OF SCN <scn>`[^parallel-scan].
- **Silent Single-Thread Fallback**: `MaxThreads()` falls back to `1` without error when SCN or extent privileges are unavailable, when an explicit `AS OF` clause is set, or when pushed `LIMIT`, `TopN`, `AGGREGATE`, or `DISTINCT` is active[^parallel-scan].

## 5. SecretManager Integration (`src/oracle_secret.cpp`)

`RegisterOracleFunctions` registers the `oracle` secret type and `CreateOracleSecretFromConfig`, which validates connection parameters and marks `password` in `redact_keys`[^secret-mgr]:

```sql
CREATE SECRET my_oracle (
    TYPE oracle,
    USER 'scott',
    PASSWORD 'tiger',
    HOST 'localhost',
    PORT 1521,
    SERVICE 'FREEPDB1'
);
ATTACH '' AS ora (TYPE oracle, SECRET my_oracle);
```

`ResolveOracleConnection` (`src/oracle_connection_resolver.cpp`) resolves secrets during `ATTACH` and table-function calls, extracting wallet paths, credentials, and service descriptors.
