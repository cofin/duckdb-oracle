---
type: Domain
title: DuckDB 2.0 Vectorized Engine, Type System & Extension APIs
description: Core DuckDB v2.0.0 vectorized execution primitives, VectorBuffer size synchronization, const/mutable Vector access, Identifier/Expression APIs, and TableFunction optimizer hooks.
x-scope: domain
x-domain: duckdb
status: stable
tags: [duckdb, vectorized-execution, datachunk, logical-type, table-function]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T05:16:06Z
    commit: 293c117
sources:
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleQueryFunction
    title: TableFunction scan execution, SetChildCardinality, and optimizer hooks
  - id: oracle-functions
    resource: repo:src/oracle_functions.cpp::RegisterOracleFunctions
    title: TableFunction registration flags for oracle_scan and oracle_query
  - id: oracle-insert
    resource: repo:src/storage/oracle_insert.cpp::PhysicalOracleInsert::GetDataInternal
    title: Physical sink source output cardinality synchronization
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink
    title: UnifiedVectorFormat input vector normalization for bulk writes
  - id: oracle-pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: DuckDB 2.0 Expression accessor methods in filter pushdown
---

# DuckDB 2.0 Vectorized Engine, Type System & Extension APIs

<!-- truth: start -->
- Always call `output.SetChildCardinality(row_count)` (never `SetCardinalityUnsafe(row_count)`) after populating flat vectors via `FlatVector::GetDataMutable`, `FlatVector::SetNull`, or `StringVector::AddString`, because DuckDB `v2.0.0` `VectorOperations::IsNull` iterates over each `VectorBuffer`'s `v_size` rather than `DataChunk::size()`[^oracle-scan][^oracle-insert].
- Use `FlatVector::GetDataMutable<T>`, `FlatVector::ValidityMutable`, `FlatVector::SetNull`, and `ListVector::GetEntryMutable` for writable vector access, and `col_vec.ToUnifiedFormat(vdata)` for arbitrary sink input vectors[^oracle-write].
- Use `duckdb::Identifier` in `table_function_bind_t` (`vector<Identifier> &names`) and `Catalog::GetDefaultSchema()` (`optional<Identifier>`), and use `expr.GetExpressionClass()` / `expr.GetExpressionType()` / `expr.GetReturnType()` / `expr.GetAlias()` on `Expression` nodes[^oracle-pushdown].
- Wire DuckDB 2.0 `TableFunction` optimizer callbacks on `oracle_scan`, `oracle_query`, and catalog scans (`projection_pushdown = true`, `filter_pushdown = false`, `pushdown_complex_filter = OraclePushdownComplexFilter`, `get_bind_info`, `get_table_entry`, `cardinality`, `to_string`), routing all `WHERE` predicates through `OraclePushdownComplexFilter` and pruning unused columns via `BuildOutputColumnMapping` in `OracleInitGlobal`[^oracle-functions][^oracle-pushdown][^oracle-scan].
<!-- truth: end -->

DuckDB (`v2.0.0`) executes queries using a vectorized Morsel-driven pipeline where operators process batches of up to `STANDARD_VECTOR_SIZE` (`2048`) rows in `DataChunk` objects[^oracle-scan].

## DataChunk & VectorBuffer Memory Architecture (`v2.0.0`)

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
| - ChildVector: Vector of LogicalType::FLOAT (ListVector::GetEntryMutable)         |
+-----------------------------------------------------------------------------------+
```

### Key Vector Primitives & DuckDB 2.0 Contracts

1. **`DataChunk::SetChildCardinality(count)` vs `SetCardinalityUnsafe(count)`**[^oracle-scan][^oracle-insert]:
   - Every `VectorBuffer` in DuckDB `v2.0.0` tracks its own element count (`v_size`, returned by `vector.size()`).
   - Core vectorized operators such as `VectorOperations::IsNull` and `VectorOperations::IsNotNull` (`duckdb/src/common/vector_operations/null_operations.cpp`) iterate over `0..input.size()`, not `DataChunk::size()`.
   - Table functions (`OracleQueryFunction` in `src/oracle_scan.cpp`) and physical source operators (`PhysicalOracleInsert::GetDataInternal` in `src/storage/oracle_insert.cpp`) that populate vectors via `FlatVector::GetDataMutable`, `FlatVector::SetNull`, or `StringVector::AddString` **must** call `output.SetChildCardinality(row_count)` (which calls `FlatVector::SetSize(v, row_count)` on every flat/constant child vector and sets `DataChunk::count`) rather than `SetCardinalityUnsafe(row_count)`.

2. **Strict Const vs Mutable Vector Access (`v2.0.0`)**:
   - Read-only access uses `FlatVector::GetData<T>(const Vector &)`, `FlatVector::Validity(const Vector &)`, and `ListVector::GetEntry(const Vector &)`.
   - Writable access requires `FlatVector::GetDataMutable<T>(Vector &)`, `FlatVector::ValidityMutable(Vector &)`, `FlatVector::SetNull(Vector &, idx_t, bool)`, and `ListVector::GetEntryMutable(Vector &)`.
   - Temporary vectors constructed for casting or intermediate evaluation use `VectorDataInitialization::UNINITIALIZED`:
     ```cpp
     Vector varchar_vec(LogicalType::VARCHAR, VectorDataInitialization::UNINITIALIZED);
     ```

3. **`UnifiedVectorFormat` for Arbitrary Input Vectors**[^oracle-write]:
   - Physical sink operators (`OracleWriteGlobalState::Sink` in `src/storage/oracle_write.cpp`) receive chunks whose columns may be `FLAT_VECTOR`, `CONSTANT_VECTOR`, or `DICTIONARY_VECTOR`.
   - Call `chunk.data[col_idx].ToUnifiedFormat(unified_formats[col_idx])` once per column and index via `auto idx = vdata.sel->get_index(row_idx)` and `vdata.validity.RowIsValid(idx)` combined with `UnifiedVectorFormat::GetData<T>(vdata)` on fast paths.

4. **`string_t` Inlining & Zero-Copy Slicing**:
   - Strings $\le 12$ bytes are stored inline inside the 16-byte `string_t` struct; strings $> 12$ bytes store a 4-byte length, 4-byte prefix, and 8-byte pointer into the vector's `StringHeap`.
   - Use `StringVector::AddString(vector, ptr, len)` for `VARCHAR` / `JSON` output and `StringVector::AddStringOrBlob(vector, ptr, len)` for `BLOB` output (`src/oracle_type_conversion.cpp`).

## DuckDB 2.0 Catalog, Identifier & Expression APIs

1. **`duckdb::Identifier` in Bind & Schema Signatures**:
   - `table_function_bind_t` receives `vector<Identifier> &names` (`names.emplace_back(col_name)`), whereas `StringUtil::Join` requires `vector<string>`.
   - `Catalog::GetDefaultSchema()` returns `optional<Identifier>` (`src/include/oracle_catalog.hpp`, `src/storage/oracle_schema_entry.cpp`).
   - `SchemaCatalogEntry::Scan(ClientContext &context, CatalogType type, const std::function<void(CatalogEntry &)> &callback)` requires the `ClientContext &` overload when enumerating entries for `duckdb_tables()` and `duckdb_views()`.

2. **Encapsulated `Expression` & `ParsedExpression` Accessors**[^oracle-pushdown]:
   - Direct member fields (`expr.expression_class`, `expr.type`, `expr.return_type`, `expr.alias`) are private in DuckDB `v2.0.0`.
   - Use `expr.GetExpressionClass()`, `expr.GetExpressionType()`, `expr.GetReturnType()`, and `expr.GetAlias()` (`src/oracle_pushdown.cpp`).

## DuckDB LogicalType Hierarchy (`src/oracle_type_registry.cpp`)

- **Primitives**: `BOOLEAN`, `TINYINT`, `SMALLINT`, `INTEGER`, `BIGINT`, `HUGEINT`, `FLOAT`, `DOUBLE`.
- **Fixed-Point Decimals**: `LogicalType::DECIMAL(width, scale)` ($1 \le \text{width} \le 38$). When `width == scale` (such as overscaled `NUMBER(2, 5)` mapped to `DECIMAL(5, 5)`), DuckDB's `DECIMAL::VARCHAR` formatter omits the leading zero (for example `.00012` instead of `0.00012`).
- **Temporal Types**: `DATE`, `TIMESTAMP` (target type for Oracle `DATE`, `TIMESTAMP`, and normalized `TIMESTAMP WITH [LOCAL] TIME ZONE`), `TIMESTAMP_TZ`.
- **JSON & Nested Types**:
  - `LogicalType::JSON()`: Alias over `VARCHAR` used for Oracle 21c/23ai native `JSON` (`SQLT_JSON`).
  - `LogicalType::LIST(child_type)`: Variable-length list used for Oracle 23ai `VECTOR` columns (`FLOAT` or `DOUBLE` elements).
  - `LogicalType::GEOMETRY` / `LogicalType::GEOMETRY("EPSG:<srid>")`: Native DuckDB geometry type populated via WKT from `SDO_UTIL.TO_WKTGEOMETRY`.

## TableFunction Registration & Optimizer Hooks (`src/oracle_functions.cpp`)

`RegisterOracleFunctions` (`src/oracle_functions.cpp`) registers `oracle_scan` and `oracle_query` with the same optimizer callbacks used by `OracleTableEntry::GetScanFunction` (`src/storage/oracle_table_entry.cpp`)[^oracle-functions]:

```cpp
auto oracle_scan_func =
    TableFunction("oracle_scan", {LogicalType::VARCHAR, LogicalType::VARCHAR, LogicalType::VARCHAR},
                  OracleQueryFunction, OracleScanBind, OracleInitGlobal, nullptr);
oracle_scan_func.filter_pushdown = false;
oracle_scan_func.pushdown_complex_filter = OraclePushdownComplexFilter;
oracle_scan_func.projection_pushdown = true;
oracle_scan_func.get_bind_info = OracleGetBindInfo;
oracle_scan_func.get_table_entry = OracleGetTableEntry;
oracle_scan_func.cardinality = OracleCardinality;
oracle_scan_func.to_string = OracleToString;
```

### Optimizer & Execution Callbacks

| Callback / Flag | Implementation | Purpose |
| :--- | :--- | :--- |
| `projection_pushdown = true` | `OracleInitGlobal` + `BuildOutputColumnMapping` (`src/oracle_scan.cpp`) | Maps `input.column_ids` and `input.projection_ids` so only referenced columns appear in the generated Oracle `SELECT` list and `OCIDefineByPos` buffers. |
| `filter_pushdown = false` | `RegisterOracleFunctions` (`src/oracle_functions.cpp`) | Disables DuckDB table-filter pushdown so all `WHERE` predicates route through `pushdown_complex_filter` with unified Oracle SQL translation and fallback handling. |
| `pushdown_complex_filter` | `OraclePushdownComplexFilter` (`src/oracle_pushdown.cpp`) | Extracts comparisons, `BETWEEN`, `IS [NOT] NULL`, `IN`, and `LIKE` (`~~`, `like_escape`, `prefix`, `suffix`, `contains`) into Oracle `WHERE` clauses while keeping unsupported expressions in `residual_expressions` for DuckDB local evaluation. |
| `get_bind_info` | `OracleGetBindInfo` (`src/oracle_scan.cpp`) | Returns `BindInfo(*bind_data.table_entry)` for catalog table scans or `BindInfo(ScanType::EXTERNAL)` for raw queries. |
| `get_table_entry` | `OracleGetTableEntry` (`src/oracle_scan.cpp`) | Exposes `optional_ptr<CatalogEntry>(bind_data.table_entry)` to DuckDB optimizer rules (`LogicalGet::GetTable()`). |
| `cardinality` | `OracleCardinality` (`src/oracle_scan.cpp`) | Returns `NodeStatistics(estimated_row_count)` populated from `ALL_TABLES.NUM_ROWS` during `OracleTableEntry::LoadColumns`. |
| `to_string` | `OracleToString` (`src/oracle_scan.cpp`) | Surfaces `Table` / `Query` and pushed-down `Filters` in `EXPLAIN` plan output. |
