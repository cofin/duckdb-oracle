---
type: Pattern
title: "OCI Batch Operations: Array Fetch & Array Bind"
description: High-throughput batch data transfer patterns between DuckDB vectors and Oracle OCI using native binary array fetching, async prefetch, and bulk array binding.
x-scope: pattern
x-domain: oracle
status: stable
tags: [oracle, oci, batch-processing, array-fetch, array-bind]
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
    title: Native binary scan defines, execute-and-fetch, double-buffered async prefetch, and indicator scan
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::SinkFormatted
    title: Cross-chunk array bind staging, geometric buffer growth, selective rebind, and async write execution
  - id: oracle-write-finalize
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::FinalizeAndCommit
    title: Final-batch OCI_COMMIT_ON_SUCCESS commit fusion
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::PopulateOracleOutputColumn
    title: Binary scalar memcpy, SQLT_NUM base-100 decimal decode, OCIDateTime, and direct VECTOR list writes
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: 256-row batched OCI metadata queries matching OCI_ATTR_PREFETCH_ROWS = 256
---

# OCI Batch Operations: Array Fetch & Array Bind

<!-- truth: start -->
- Scan defines use native binary buffers: `BIGINT` (`SQLT_INT` 8B), `FLOAT` (`SQLT_BFLOAT` 4B), `DOUBLE` (`SQLT_BDOUBLE` 8B), `DATE` (`SQLT_DAT` 7B), `DECIMAL` (`SQLT_NUM` 21B base-100 decode into `int16_t`/`int32_t`/`int64_t`/`hugeint_t`), and `TIMESTAMP`/`TZ`/`LTZ` (`OCIDateTimeArray`). `BLOB`/`RAW` use `SQLT_BIN`, while text, `JSON`, `VECTOR`, `GEOMETRY`, and `oracle_number_as = 'VARCHAR'` use compact `SQLT_CHR` (`+ SQLCS_NCHAR` when needed)[^oracle-scan][^type-conv].
- Branchless OR-reduction (`ind_mask |= inds[r]`) detects all-valid columns in one pass. It enables single `std::memcpy` for `BIGINT`/`FLOAT`/`DOUBLE`, direct `ListVector::Reserve` child writes for `VECTOR`, and `output.SetChildCardinality(rows_fetched)`[^oracle-scan][^type-conv].
- Scans fuse execute-and-fetch via `OCIStmtExecute(..., iters = fetch_size, ...)` and record the initial batch in `OracleDebugRecordFetch`. After `full_batches >= 2`, a double-buffered async prefetch thread (`OCI_THREADED`) fetches the next batch concurrently[^oracle-scan].
- `OracleConnection::QueryWithStringBinds()` (`src/oracle_connection.cpp`) fetches catalog metadata in 256-row batches (`METADATA_FETCH_ROWS = 256`), matching `OCI_ATTR_PREFETCH_ROWS = 256`[^oracle-conn].
- Write pipelines (`src/storage/oracle_write.cpp`) grow string/binary buffers geometrically (`64B..65535B`) with selective per-column rebind, bind `TIMESTAMP`/`TZ`/`LTZ` via `OCIDateTimeArray`, and accumulate across chunks up to `max_batch_size`[^oracle-write].
- `OracleWriteFinalize` fuses the final staged batch with `OCI_COMMIT_ON_SUCCESS`, and multi-batch writes activate async double-buffered execution once `submitted_batches >= 2`[^oracle-write][^oracle-write-finalize].
- Anti-Pattern: Row-by-row `OCIStmtFetch2(..., 1, ...)` or per-row `col_vec.GetValue(row_idx)` in write sinks.
  - Reason: Incurs one SQL*Net round-trip or `duckdb::Value` heap allocation per row, degrading throughput by 10x–100x[^oracle-scan][^oracle-write].
<!-- truth: end -->

Sequential, single-row round-trips over SQL*Net introduce high network latency. High-throughput transfers batch data at the OCI transport layer to match DuckDB's vectorized execution model[^oracle-scan][^oracle-write].

## 1. High-Throughput Binary Array Fetching

In `src/oracle_scan.cpp`, DuckDB defines native binary buffers per column, fuses execute-and-fetch on the first batch, and overlaps network fetches with vector conversion[^oracle-scan]:

```cpp
// 1. Configure prefetch and timeout attributes on the cached statement
ub4 prefetch_rows = static_cast<ub4>(OracleEffectivePrefetchRows(settings)); // Default: 1024
CheckOCIError(OCIAttrSet(stmt.get(), OCI_HTYPE_STMT, &prefetch_rows, 0,
                         OCI_ATTR_PREFETCH_ROWS, errhp),
              errhp, "Failed to set OCI prefetch rows");

// 2. Define native binary or compact text output buffers per projected column
//    SQLT_INT (8B), SQLT_BFLOAT (4B), SQLT_BDOUBLE (8B), SQLT_DAT (7B),
//    SQLT_NUM (21B), OCIDateTimeArray (TIMESTAMP/TZ/LTZ), SQLT_BIN, or SQLT_CHR
OCIDefineByPos(stmt.get(), &defnp, errhp, col + 1, value_ptr, element_size,
               plan.define_type, indicator_array.data(), return_lens.data(),
               nullptr, OCI_DEFAULT);
if (plan.define_type == SQLT_CHR && plan.charset_form == SQLCS_NCHAR) {
    ApplyNCharDefineAttributes(defnp, errhp); // SQLCS_NCHAR before CHARSET_ID=873
}
OCIDefineArrayOfStruct(defnp, errhp, element_size, sizeof(sb2), sizeof(ub2), 0);

// 3. Direct execute-and-fetch on first batch (iters = fetch_size)
sword status = OCIStmtExecute(svchp, stmt.get(), errhp, fetch_size, 0,
                              nullptr, nullptr, OCI_DEFAULT);
OracleDebugRecordFetch(rows_fetched);

// 4. Subsequent batches use OCIStmtFetch2; after full_batches >= 2, an async
//    prefetch worker (OCI_THREADED + dedicated OCIHandlePtr<OCIError>) fills
//    the alternate double buffer while the main thread converts the current batch
```

### Native Binary Scan Defines & Direct Vector Population

- **Fixed-Width Binary Scalars**: `BIGINT` uses `SQLT_INT` (8B), `FLOAT` uses `SQLT_BFLOAT` (4B), and `DOUBLE` uses `SQLT_BDOUBLE` (8B)[^oracle-scan].
- **Binary `DATE` & `DECIMAL`**: `DATE` uses 7-byte `SQLT_DAT` decoded directly to `timestamp_t` without text parsing. `DECIMAL` uses 21-byte `SQLT_NUM` with pure-C++ base-100 decoding (`DecodeOracleBinaryNumber`) directly into `int16_t`, `int32_t`, `int64_t`, or `hugeint_t`[^type-conv].
- **Descriptor Arrays for `TIMESTAMP*`**: `TIMESTAMP`, `TIMESTAMP WITH TIME ZONE`, and `TIMESTAMP WITH LOCAL TIME ZONE` bind pre-allocated `OCIDateTimeArray` handles (`SQLT_TIMESTAMP`, `SQLT_TIMESTAMP_TZ`, `SQLT_TIMESTAMP_LTZ`) decoded via `OCIDateTimeGetDate`, `OCIDateTimeGetTime`, and `OCIDateTimeGetTimeZoneOffset`[^oracle-scan][^type-conv].
- **Binary & Compact Text Columns**: `BLOB` and `RAW` define `SQLT_BIN` (preserving exact bytes including trailing `0x00`). Text, `JSON`, `VECTOR`, `GEOMETRY`, and `oracle_number_as = 'VARCHAR'` define compact `SQLT_CHR` (`+ SQLCS_NCHAR` and `CHARSET_ID = 873` for national text) within the `65535`-byte `ub2` OCI limit[^oracle-scan][^type-conv].
- **Branchless Indicator Reduction & Fast Copies**: Each batch runs a branchless OR-reduction (`ind_mask |= inds[r]`) across indicators before checking for truncation (`ind == -2 || ind > 0`). When `ind_mask == 0`, `PopulateBinaryScalarColumn` copies `BIGINT`, `FLOAT`, and `DOUBLE` columns in one `std::memcpy`[^oracle-scan][^type-conv].
- **Direct `VECTOR` List Writes**: `PopulateVectorListColumn` parses serialized `VECTOR` elements directly into `ListVector::Reserve` child buffers with `std::memcpy`, avoiding per-element `duckdb::Value` allocations. Every scan chunk finishes with `output.SetChildCardinality(rows_fetched)`[^oracle-scan][^type-conv].
- **Direct Execute-and-Fetch & Async Prefetch**: The initial `OCIStmtExecute(..., iters = fetch_size, ...)` saves a round-trip and records its rows via `OracleDebugRecordFetch`. Once `full_batches >= 2` and `fetch_status != OCI_NO_DATA`, `OracleScanStreamState` decodes `OCIDateTime` columns first and dispatches `OCIStmtFetch2` into the alternate buffer on a background thread (`OCI_THREADED`)[^oracle-scan].

### Tuning Prefetch, Array Sizing & Metadata Queries

- **`oracle_prefetch_rows`** (default: `1024`): Controls rows requested ahead from the Oracle server cache into the local SQL*Net receive buffer.
- **`oracle_prefetch_memory`** (default: `0` = automatic): Memory budget for prefetch buffers in bytes (up to 1 GiB).
- **`oracle_array_size`** (default: `256`): Rows fetched per execute or `OCIStmtFetch2` call (`<= STANDARD_VECTOR_SIZE = 2048`).
- **`oracle_call_timeout_ms`** (default: `30000`): Per-round-trip OCI call timeout in milliseconds (`0` disables timeout, max `3,600,000`).
- **`oracle_stmt_cache_size`** (default: `20`): Per-session OCI prepared statement cache capacity (`0` disables caching, max `1024`).
- **256-Row Metadata Batch Fetching**: `OracleConnection::QueryWithStringBinds()` (`src/oracle_connection.cpp`) fetches catalog dictionary queries in 256-row arrays (`METADATA_FETCH_ROWS = 256`), matching `OCI_ATTR_PREFETCH_ROWS = 256`, with `SQLT_CHR` (+ `SQLCS_NCHAR` and `CHARSET_ID = 873` when required) and `OCIDefineArrayOfStruct`[^oracle-conn].

## 2. Bulk Array Binding for Writes (Sink Pattern)

During `INSERT INTO ora.table SELECT ...`, `PhysicalOracleInsert` formats chunks locally via `OracleWritePrepareChunk` and stages them into `OracleWriteGlobalState::SinkFormatted` (`src/storage/oracle_write.cpp`)[^oracle-write]:

```
DuckDB DataChunk (Formatted Locally via UnifiedVectorFormat)
       |
       v  (Accumulated Across Chunks up to max_batch_size in Double Buffer)
+------------------------------------------------------------------------+
| Col 0: int64_t values[max_batch_size]          ind: sb2[]              |
| Col 1: char str_values[max_batch_size][64..65535]  ind: sb2[] len: ub2 |
| Col 2: OCIDate / OCIDateTimeArray              ind: sb2[]              |
+------------------------------------------------------------------------+
       |
       v  (Selective OCIBindByPos + OCIBindArrayOfStruct on growth/buffer switch)
OCIBindByPos(stmt, &bindhp, errhp, col + 1, value_ptr, element_size,
             SQLT_INT | SQLT_BDOUBLE | SQLT_ODT | SQLT_TIMESTAMP* | SQLT_BIN | SQLT_CHR, ...)
       |
       v  (Async execute when submitted_batches >= 2; final batch uses OCI_COMMIT_ON_SUCCESS)
OCIStmtExecute(svchp, stmt, errhp, iters /* staged_rows */, 0,
               nullptr, nullptr, execute_mode /* OCI_DEFAULT or OCI_COMMIT_ON_SUCCESS */);
```

### Column-Wise Array Binding Invariants

1. **Geometric Buffer Growth & Selective Rebind**: Variable-width `SQLT_CHR` (`+ SQLCS_NCHAR` and `CHARSET_ID = 873` for national text) and `SQLT_BIN` buffers start at 64 bytes (`OracleWriteInitialBufferSize`). They grow geometrically (`max(old * 2, aligned)`) up to the `65535`-byte `ub2` OCI limit and rebind (`needs_rebind`) only the columns that resized or when switching double buffers using a shared `bind_handles` array on `OracleWriteGlobalState`[^oracle-write].
2. **Binary Temporal & Decimal Write Rules**: `DATE` binds via 7-byte `OCIDate` (`SQLT_ODT`), while `TIMESTAMP`, `TIMESTAMP WITH TIME ZONE`, and `TIMESTAMP WITH LOCAL TIME ZONE` bind pre-allocated `OCIDateTimeArray` handles populated with `OCIDateTimeConstruct`. `FLOAT`/`DOUBLE` writes targeting `NUMBER`/`FLOAT` bind shortest decimal text (`SQLT_CHR` via `duckdb_fmt::format_to`), while `BINARY_FLOAT`/`BINARY_DOUBLE` bind `SQLT_BDOUBLE`[^oracle-write].
3. **Cross-Chunk Accumulation & Final-Batch Commit Fusion**: `SinkFormatted` accumulates rows across multiple DuckDB chunks up to `max_batch_size` before flushing. On `Finalize`, `OracleWriteGlobalState::FinalizeAndCommit()` executes the remaining staged rows with `OCI_COMMIT_ON_SUCCESS`, eliminating an extra `OCITransCommit` round-trip[^oracle-write][^oracle-write-finalize].
4. **Async Multi-Batch Execution & Rollback**: Once `submitted_batches >= 2` (two or more write batches), non-final flushes execute `OCIStmtExecute` on a background worker thread with a dedicated `OCIHandlePtr<OCIError>` (`worker_errhp`) while the main thread stages the alternate buffer. Any error or destructor teardown joins the worker thread first and rolls back uncommitted work via `OCITransRollback`[^oracle-write].
