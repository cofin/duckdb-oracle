---
type: Pattern
title: "OCI Batch Operations: Array Fetch & Array Bind"
description: High-throughput batch data transfer patterns between DuckDB vectors and Oracle OCI using array fetching and bulk array binding.
x-scope: pattern
x-domain: oracle
status: stable
tags: [oracle, oci, batch-processing, array-fetch, array-bind]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T05:25:00Z
    commit: 293c117
sources:
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleQueryFunction
    title: Array fetch buffer definition, OCIStmtFetch2 batching, and column-major vector population
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink
    title: Column-wise contiguous array bind buffers and batch OCIStmtExecute
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn
    title: Column-batch DuckDB vector population with hoisted type dispatch and direct decimal parsing
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: 64-row batched OCI metadata queries with SQLT_CHR and SQLCS_NCHAR defines
---

# OCI Batch Operations: Array Fetch & Array Bind

<!-- truth: start -->
- Fetch scan rows in blocks (`oracle_array_size`, default `256`, max `STANDARD_VECTOR_SIZE = 2048`) via `OCIStmtFetch2` with `OCI_ATTR_PREFETCH_ROWS` (`oracle_prefetch_rows`, default `1024`), define buffers with `SQLT_CHR` (setting `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873` for national text) or `SQLT_BIN` within the `65535`-byte `FP-OCI-02` cap, populate vectors column-by-column in `PopulateOracleOutputColumn`, and call `output.SetChildCardinality(rows_fetched)`[^oracle-scan][^type-conv].
- Fetch catalog metadata in `OracleConnection::QueryWithStringBinds` (`src/oracle_connection.cpp`) in `64`-row arrays (`METADATA_FETCH_ROWS = 64`) using `SQLT_CHR` (+ `SQLCS_NCHAR` defines when required) and `OCIDefineArrayOfStruct`[^oracle-conn].
- Bind write batches in `OracleWriteGlobalState::Sink` (`src/storage/oracle_write.cpp`) using `UnifiedVectorFormat`, contiguous column buffers (`SQLT_INT`, `SQLT_BDOUBLE`, `SQLT_CHR` with `duckdb_fmt::format` for `FLOAT`/`DOUBLE` to `NUMBER` and `+ SQLCS_NCHAR` for national strings, `SQLT_ODT`, `SQLT_BIN`), parallel `sb2` indicators, and `OCIStmtExecute(..., iters = batch_rows, ..., OCI_DEFAULT)`. String and binary write buffers start at `64` bytes and grow up to `65535` bytes (`FP-OCI-02`), and batch failures roll back via `OCITransRollback`[^oracle-write].
- Anti-Pattern: Row-by-row `OCIStmtFetch2(..., 1, ...)` or per-row `col_vec.GetValue(row_idx)` in write sinks.
  - Reason: Incurs one SQL*Net round-trip or `duckdb::Value` heap allocation per row, degrading throughput by 10x–100x[^oracle-scan][^oracle-write].
<!-- truth: end -->

Sequential, single-row round-trips over SQL*Net introduce high network latency. High-throughput data movement batches transfers at the OCI transport layer, aligned with DuckDB's vectorized execution model[^oracle-scan][^oracle-write].

## 1. High-Throughput Array Fetching

In `src/oracle_scan.cpp`, DuckDB fetches rows in blocks rather than row-by-row[^oracle-scan]:

```cpp
// 1. Configure prefetch and timeout attributes on the cached statement before execute
ub4 prefetch_rows = static_cast<ub4>(OracleEffectivePrefetchRows(settings)); // Default: 1024
CheckOCIError(OCIAttrSet(stmt.get(), OCI_HTYPE_STMT, &prefetch_rows, 0,
                         OCI_ATTR_PREFETCH_ROWS, errhp),
              errhp, "Failed to set OCI prefetch rows");

ub4 call_timeout_ms = static_cast<ub4>(settings.call_timeout_ms); // Default: 30000 ms
CheckOCIOptionalAttributeORA24315(
    OCIAttrSet(stmt.get(), OCI_HTYPE_STMT, &call_timeout_ms, 0,
               OCI_ATTR_CALL_TIMEOUT, errhp),
    errhp, "Failed to set OCI statement call timeout");

// 2. Define output column buffers as contiguous arrays (SQLT_CHR or SQLT_BIN)
for (idx_t col = 0; col < column_count; col++) {
    OCIDefineByPos(stmt.get(), &defnp, errhp, col + 1,
                   column_buffers[col].data(), buffer_size,
                   sqlt_type /* SQLT_CHR or SQLT_BIN */, indicator_array.data(),
                   return_lens.data(), nullptr, OCI_DEFAULT);
    if (sqlt_type == SQLT_CHR && charset_form == SQLCS_NCHAR) {
        ApplyNCharDefineAttributes(defnp, errhp); // SQLCS_NCHAR before CHARSET_ID=873
    }
    OCIDefineArrayOfStruct(defnp, errhp, buffer_size, sizeof(sb2), sizeof(ub2), 0);
}

// 3. Fetch an entire batch into client buffers in one syscall
sword status = OCIStmtFetch2(stmt.get(), errhp, array_size, OCI_FETCH_NEXT, 0, OCI_DEFAULT);
```

### Tuning Prefetch, Array Sizing & Timeouts

- **`oracle_prefetch_rows`** (default: `1024`): Controls how many rows the Oracle client library requests ahead from the server cache into the local SQL*Net receive buffer. (Connection session initialization sets `OCI_ATTR_PREFETCH_ROWS = 256` on the setup statement.)
- **`oracle_prefetch_memory`** (default: `0` = automatic): Bounded memory budget for prefetch buffers in bytes (up to 1 GiB).
- **`oracle_array_size`** (default: `256`): Number of rows fetched per `OCIStmtFetch2` invocation directly into the C++ application arrays (`<= STANDARD_VECTOR_SIZE = 2048`).
- **`oracle_call_timeout_ms`** (default: `30000`): Per-round-trip OCI call timeout in milliseconds (`0` disables timeout, max `3,600,000`).
- **`oracle_stmt_cache_size`** (default: `20`): Per-session OCI prepared statement cache capacity (`0` disables caching, max `1024`).
- **Column-Batch Vector Population (`PopulateOracleOutputColumn`)**: `OracleQueryFunction` (`src/oracle_scan.cpp`) calls `PopulateOracleOutputColumn` (`src/oracle_type_conversion.cpp`) once per projected column, hoisting `target_type.id()` dispatch outside the row loop. It parses `DECIMAL` columns directly into flat vectors via `TryDecimalStringCast`, reads `SQLT_CHR` and `SQLT_BIN` cells with exact `return_lens` via `RawSlice` (preserving trailing `0x00` bytes on `SQLT_BIN`), and synchronizes vector sizes via `output.SetChildCardinality(rows_fetched)`[^oracle-scan][^type-conv].
- **64-Row Metadata Batch Fetching**: `OracleConnection::QueryWithStringBinds` (`src/oracle_connection.cpp`) executes catalog dictionary queries in `64`-row batches (`METADATA_FETCH_ROWS = 64`) with `SQLT_CHR` defines (`+ SQLCS_NCHAR` and `OCI_ATTR_CHARSET_ID = 873` for national columns) and `OCIDefineArrayOfStruct`, eliminating single-row fetch round-trips during schema discovery[^oracle-conn].

## 2. Bulk Array Binding for Writes (Sink Pattern)

During `INSERT INTO ora.table SELECT ...`, DuckDB pushes data through `PhysicalOracleInsert` into `src/storage/oracle_insert.cpp` and `src/storage/oracle_write.cpp`[^oracle-write]:

```
DuckDB DataChunk (Vector of Rows, up to 2048)
       |
       v  (Transposed Column-Wise into Contiguous Buffers)
+-------------------------------------------------------------------+
| Col 0: int64_t values[2048]          indicators: sb2 ind[2048]    |
| Col 1: char str_values[2048][64..65535]  ind: sb2[2048] len: ub2  |
| Col 2: OCIDate date_values[2048]     indicators: sb2 ind[2048]    |
+-------------------------------------------------------------------+
       |
       v  (Bound with OCIBindByPos: SQLT_INT, SQLT_CHR [+ SQLCS_NCHAR], SQLT_BIN, SQLT_BDOUBLE, SQLT_ODT)
OCIBindByPos(stmt, &bindhp, errhp, 1, values, sizeof(int64_t),
             SQLT_INT, ind, lengths, nullptr, 0, nullptr, OCI_DEFAULT);
       |
       v  (Executed with iters = current_batch_rows)
OCIStmtExecute(svchp, stmt, errhp, iters /* current_batch_rows */, 0,
               nullptr, nullptr, OCI_DEFAULT);
```

### Column-Wise Array Binding Invariants

1. **Contiguous Storage, Dynamic Growth & `FP-OCI-02`**: Column buffers are contiguous across all rows in the batch. String (`SQLT_CHR`, setting `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873` for national columns) and binary (`SQLT_BIN`) buffers start at `64` bytes via `OracleWriteInitialBufferSize` (down from the earlier `4096`-byte floor). They grow and rebind on demand up to the `65535`-byte `FP-OCI-02` cap (`NumericLimits<ub2>::Maximum()`). `DATE` columns bind via 7-byte `OCIDate` (`SQLT_ODT`) structs, and `FLOAT`/`DOUBLE` writes targeting non-binary `NUMBER`/`FLOAT` columns bind as shortest decimal text (`SQLT_CHR` via `duckdb_fmt::format`)[^oracle-write].
2. **Indicator Parallelism**: Each column buffer requires an `sb2` indicator array (and `ub2` length array for exact `SQLT_CHR`/`SQLT_BIN` byte lengths) of equal length. For every row `i`, `indicators[i] = 0` when valid and `-1` when `NULL`.
3. **Execution Iterations (`iters`) & Rollback**: In `OCIStmtExecute`, pass `iters = current_batch_rows` with `OCI_DEFAULT`. Oracle processes all `N` rows in a single batch round-trip, and `OracleWriteGlobalState` rolls back the active transaction via `OCITransRollback` if any batch execution fails before `Finalize` commits[^oracle-write].
