---
type: Domain
title: DuckDB 2.0 Vectorized Engine, Type System & Extension APIs
description: Core DuckDB v2.0.1 vectorized execution primitives, VectorBuffer size synchronization, const/mutable Vector access, Identifier/Expression APIs, optimizer extension, and TableFunction hooks.
x-scope: domain
x-domain: duckdb
status: stable
tags: [duckdb, vectorized-execution, datachunk, logical-type, table-function, optimizer-extension]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T19:45:00Z
    commit: 66879cd
sources:
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleQueryFunction
    title: TableFunction scan execution, SetChildCardinality, and optimizer hooks
  - id: oracle-local
    resource: repo:src/oracle_scan.cpp::OracleInitLocal
    title: Local table function state initialization for parallel AS OF SCN scans
  - id: oracle-functions
    resource: repo:src/oracle_functions.cpp::RegisterOracleFunctions
    title: TableFunction registration flags for oracle_scan and oracle_query
  - id: oracle-optimizer
    resource: repo:src/oracle_optimizer.cpp::RegisterOracleOptimizerExtension
    title: OptimizerExtension static table_filter lifting and LIMIT/TopN/AGGREGATE/DISTINCT rewrites
  - id: oracle-insert
    resource: repo:src/storage/oracle_insert.cpp::PhysicalOracleInsert::GetDataInternal
    title: Physical sink source output cardinality synchronization
  - id: oracle-write-sink
    resource: repo:src/storage/oracle_write.cpp::OracleWriteSinkFormatted
    title: Formatted write staging, cross-chunk buffering, and double-buffered async execution
  - id: oracle-write-finalize
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::FinalizeAndCommit
    title: Final-batch OCI_COMMIT_ON_SUCCESS fusion and statement-atomic rollback
  - id: oracle-pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: DuckDB 2.0 Expression accessor methods in filter pushdown
---

# DuckDB 2.0 Vectorized Engine, Type System & Extension APIs

<!-- truth: start -->
- Always call `output.SetChildCardinality(row_count)` (never `SetCardinalityUnsafe(row_count)`) after mutating flat vectors via `FlatVector::GetDataMutable`, `FlatVector::SetNull`, or `StringVector::AddString`, because DuckDB `v2.0.1` `VectorOperations::IsNull` reads each `VectorBuffer`'s `v_size`[^oracle-scan][^oracle-insert].
- Use `FlatVector::GetDataMutable<T>`, `FlatVector::ValidityMutable`, `FlatVector::SetNull`, and `ListVector::GetChildMutable` for writable access. Use `col.ToUnifiedFormat(vdata)` in `OracleWritePrepareChunk` before `OracleWriteSinkFormatted` and `OracleWriteGlobalState::FinalizeAndCommit`[^oracle-write-sink][^oracle-write-finalize].
- Use `duckdb::Identifier` in `table_function_bind_t` (`vector<Identifier> &names`) and `Catalog::GetDefaultSchema()` (`optional<Identifier>`). Read `Expression` nodes through `GetExpressionClass()`, `GetExpressionType()`, `GetReturnType()`, and `GetAlias()`[^oracle-pushdown].
- Wire `oracle_scan` and `OracleTableEntry::GetScanFunction` with `projection_pushdown = true`, `filter_pushdown = true`, `filter_prune = false`, `supports_pushdown_type = OracleSupportsPushdownType`, `TableFunctionInitialization::INITIALIZE_ON_EXECUTE`, `pushdown_complex_filter = OraclePushdownComplexFilter`, `OracleInitLocal`, and `RegisterOracleOptimizerExtension`[^oracle-functions][^oracle-local][^oracle-optimizer][^oracle-pushdown].
<!-- truth: end -->

DuckDB (`v2.0.1`) runs queries using a vectorized Morsel-driven pipeline that processes batches of up to `STANDARD_VECTOR_SIZE` (`2048`) rows in `DataChunk` objects[^oracle-scan].

## DataChunk & VectorBuffer Memory Architecture (`v2.0.1`)

```
+-----------------------------------------------------------------------------------+
| DataChunk (Capacity: 2048 tuples, Count: N <= 2048)                               |
+-----------------------------------------------------------------------------------+
| Vector 0 (LogicalType::BIGINT, VectorBufferType::STANDARD_BUFFER, v_size = N)     |
| - DataBuffer: [int64_t, int64_t, ...] (FlatVector::GetDataMutable<int64_t>)       |
| - ValidityMask: Bitmask array (FlatVector::ValidityMutable / SetNull)             |
+-----------------------------------------------------------------------------------+
| Vector 1 (LogicalType::VARCHAR, VectorBufferType::STRING_BUFFER, v_size = N)      |
| - DataBuffer: [string_t, string_t, ...] (16 bytes: 4B len + 12B inline or prefix) |
| - AuxiliaryData: StringHeap (StringVector::AddString / AddStringOrBlob)           |
+-----------------------------------------------------------------------------------+
| Vector 2 (LogicalType::LIST(FLOAT), VectorBufferType::LIST_BUFFER, v_size = N)    |
| - DataBuffer: [list_entry_t, ...] (offset + length pairs)                         |
| - ChildVector: Vector of LogicalType::FLOAT (ListVector::GetChildMutable)         |
+-----------------------------------------------------------------------------------+
```

### Key Vector Primitives & DuckDB `v2.0.1` Contracts

1. **`DataChunk::SetChildCardinality(count)` vs `SetCardinalityUnsafe(count)`**[^oracle-scan][^oracle-insert]:
   - Every `VectorBuffer` in DuckDB `v2.0.1` tracks its own element count (`v_size`, returned by `vector.size()`).
   - Core vectorized operators such as `VectorOperations::IsNull` and `VectorOperations::IsNotNull` iterate over `0..input.size()`, not `DataChunk::size()`.
   - `OracleQueryFunction` (`src/oracle_scan.cpp`) and `PhysicalOracleInsert::GetDataInternal` (`src/storage/oracle_insert.cpp`) must call `output.SetChildCardinality(row_count)` so every flat or constant child vector updates its `v_size`.

2. **Const vs Mutable Vector Access (`v2.0.1`)**:
   - Read-only access uses `FlatVector::GetData<T>(const Vector &)`, `FlatVector::Validity(const Vector &)`, and `ListVector::GetChild(const Vector &)`.
   - Writable access requires `FlatVector::GetDataMutable<T>(Vector &)`, `FlatVector::ValidityMutable(Vector &)`, `FlatVector::SetNull(Vector &, idx_t, bool)`, and `ListVector::GetChildMutable(Vector &)`.
   - Temporary vectors constructed for casting or intermediate evaluation use `VectorDataInitialization::UNINITIALIZED`:
     ```cpp
     Vector varchar_vec(LogicalType::VARCHAR, VectorDataInitialization::UNINITIALIZED);
     ```

3. **`UnifiedVectorFormat` & Two-Stage Sink Writes**[^oracle-write-sink][^oracle-write-finalize]:
   - Physical sink inputs may arrive as `FLAT_VECTOR`, `CONSTANT_VECTOR`, or `DICTIONARY_VECTOR`.
   - `PhysicalOracleInsert::Sink` calls `col.ToUnifiedFormat(lstate.unified_formats[col_idx])` inside `OracleWritePrepareChunk`, then stages buffered rows in `OracleWriteSinkFormatted` and commits via `OracleWriteGlobalState::FinalizeAndCommit` (fusing `OCI_COMMIT_ON_SUCCESS` on the final batch).

4. **`string_t` Inlining & Zero-Copy Byte Spans**:
   - Strings up to 12 bytes live inline inside the 16-byte `string_t` struct. Longer strings store a 4-byte length, 4-byte prefix, and 8-byte pointer into the vector's `StringHeap`.
   - Use `StringVector::AddString(vector, ptr, len)` for `VARCHAR` and `JSON` output, and `StringVector::AddStringOrBlob(vector, ptr, len)` for `BLOB` output (`src/oracle_type_conversion.cpp`).

## DuckDB 2.0 Catalog, Identifier & Expression APIs

1. **`duckdb::Identifier` in Bind & Schema Signatures**:
   - `table_function_bind_t` receives `vector<Identifier> &names` (`names.emplace_back(col_name)`), whereas `StringUtil::Join` requires `vector<string>`.
   - `Catalog::GetDefaultSchema()` returns `optional<Identifier>` (`src/include/oracle_catalog.hpp`, `src/storage/oracle_schema_entry.cpp`).
   - `SchemaCatalogEntry::Scan(ClientContext &context, CatalogType type, const std::function<void(CatalogEntry &)> &callback)` requires the `ClientContext &` overload when enumerating entries for `duckdb_tables()` and `duckdb_views()`.

2. **Encapsulated `Expression` & `ParsedExpression` Accessors**[^oracle-pushdown]:
   - Direct member fields (`expr.expression_class`, `expr.type`, `expr.return_type`, `expr.alias`) are private in DuckDB `v2.0.1`.
   - Use `expr.GetExpressionClass()`, `expr.GetExpressionType()`, `expr.GetReturnType()`, and `expr.GetAlias()` (`src/oracle_pushdown.cpp`).

## DuckDB LogicalType Hierarchy (`src/oracle_type_registry.cpp`)

- **Primitives**: `BOOLEAN`, `TINYINT`, `SMALLINT`, `INTEGER`, `BIGINT`, `HUGEINT`, `FLOAT`, `DOUBLE`.
- **Fixed-Point Decimals**: `LogicalType::DECIMAL(width, scale)` ($1 \le \text{width} \le 38$). When `width == scale` (such as overscaled `NUMBER(2, 5)` mapped to `DECIMAL(5, 5)`), DuckDB omits the leading zero when formatting to `VARCHAR`.
- **Temporal Types**: `DATE`, `TIMESTAMP` (target type for Oracle `DATE`, `TIMESTAMP`, and UTC-normalized `TIMESTAMP WITH [LOCAL] TIME ZONE`), and `TIMESTAMP_TZ`.
- **JSON & Nested Types**:
  - `LogicalType::JSON()`: Alias over `VARCHAR` used for Oracle 21c/23ai native `JSON` (`SQLT_JSON`).
  - `LogicalType::LIST(child_type)`: Variable-length list used for Oracle 23ai `VECTOR` columns (`FLOAT` or `DOUBLE` elements).
  - `LogicalType::GEOMETRY` / `LogicalType::GEOMETRY("EPSG:<srid>")`: Native DuckDB geometry type populated via WKT from `SDO_UTIL.TO_WKTGEOMETRY`.

## TableFunction, Local State & Optimizer Extension Hooks

`RegisterOracleFunctions` (`src/oracle_functions.cpp`) registers `oracle_scan` and `oracle_query`, matching the hooks wired in `OracleTableEntry::GetScanFunction` (`src/storage/oracle_table_entry.cpp`)[^oracle-functions][^oracle-local]:

```cpp
auto oracle_scan_func =
    TableFunction("oracle_scan", {LogicalType::VARCHAR, LogicalType::VARCHAR, LogicalType::VARCHAR},
                  OracleQueryFunction, OracleScanBind, OracleInitGlobal, OracleInitLocal);
oracle_scan_func.filter_pushdown = true;
oracle_scan_func.filter_prune = false;
oracle_scan_func.supports_pushdown_type = OracleSupportsPushdownType;
oracle_scan_func.global_initialization = TableFunctionInitialization::INITIALIZE_ON_EXECUTE;
oracle_scan_func.pushdown_complex_filter = OraclePushdownComplexFilter;
oracle_scan_func.projection_pushdown = true;
oracle_scan_func.get_bind_info = OracleGetBindInfo;
oracle_scan_func.get_table_entry = OracleGetTableEntry;
oracle_scan_func.cardinality = OracleCardinality;
oracle_scan_func.to_string = OracleToString;
```

Raw `oracle_query` keeps `filter_pushdown = false` and `init_local = nullptr` while retaining `pushdown_complex_filter = OraclePushdownComplexFilter` and `projection_pushdown = true`[^oracle-functions].

### Optimizer & Execution Callbacks

| Callback / Hook | Implementation | Purpose |
| :--- | :--- | :--- |
| `projection_pushdown = true` | `OracleInitGlobal` + `BuildOutputColumnMapping` (`src/oracle_scan.cpp`) | Maps `column_ids` and `projection_ids` so only referenced columns appear in Oracle `SELECT` lists and `OCIDefineByPos` buffers. |
| `filter_pushdown = true`, `filter_prune = false` | `RegisterOracleFunctions`, `OracleTableEntry::GetScanFunction` | Enables runtime HashJoin `dynamic_filters` without dropping unpushed predicates; `supports_pushdown_type = OracleSupportsPushdownType` restricts eligible columns. |
| `INITIALIZE_ON_EXECUTE` | `TableFunctionInitialization::INITIALIZE_ON_EXECUTE` | Defers `OracleInitGlobal` until execution starts so `TryExtractOracleDynamicFilters` reads populated HashJoin build-side filters. |
| `pushdown_complex_filter` | `OraclePushdownComplexFilter` (`src/oracle_pushdown.cpp`) | Pushes comparisons, `BETWEEN`, `IS [NOT] NULL`, `IN`/`NOT IN`, `LIKE`, and recursive `OR`/`AND` predicates while preserving residual expressions. |
| `OptimizerExtension` | `RegisterOracleOptimizerExtension` (`src/oracle_optimizer.cpp`) | Lifts residual static `LogicalGet::table_filters` back into `LogicalFilter` and pushes `LIMIT`, safe `TopN`, exact `COUNT`/`MIN`/`MAX`, and `DISTINCT`[^oracle-optimizer]. |
| `init_local` & `MaxThreads()` | `OracleInitLocal` (`src/oracle_scan.cpp`) | Runs parallel `AS OF SCN` partition and `ROWID`-range scans across worker threads with per-worker streams and fallback filter executors[^oracle-local]. |
| `statistics` | `OracleTableScanStatistics` -> `OracleTableEntry::GetStatistics` | Exposes zero-RTT `StatsInfo::CANNOT_HAVE_NULL_VALUES` for `NOT NULL` columns on attached Oracle tables. |
| `get_bind_info`, `get_table_entry`, `cardinality`, `to_string` | `src/oracle_scan.cpp` | Exposes `TableCatalogEntry`, `ALL_TABLES.NUM_ROWS` cardinality estimates, and `EXPLAIN` plan metadata. |
