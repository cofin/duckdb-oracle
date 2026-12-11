---
type: Pattern
title: "DuckDB Write Pipeline: Sink, Combine & Finalize"
description: PhysicalOracleInsert sink pipeline with cached metadata, off-lock formatting, binary OCIDateTime array binds, commit fusion, and async double buffering.
x-scope: pattern
x-domain: duckdb
status: stable
tags: [duckdb, write-pipeline, sink-pattern, physical-operator, array-insert, commit-fusion]
generated:
  by: flow/0.27.0
  at: 2026-11-07T17:36:00Z
verified:
  - by: agent:bb-learn
    at: 2026-12-11T19:45:00Z
    commit: 66879cd
sources:
  - id: plan-insert
    resource: repo:src/storage/oracle_schema_entry.cpp::OracleCatalog::PlanInsert
    title: PhysicalOracleInsert planning with resolved names and cached OracleColumnMetadata
  - id: phys-insert
    resource: repo:src/storage/oracle_insert.cpp::PhysicalOracleInsert
    title: Off-lock Sink formatting, Finalize commit fusion, and GetDataInternal cardinality
  - id: write-prepare
    resource: repo:src/storage/oracle_write.cpp::OracleWritePrepareChunk
    title: Pre-computed OracleWriteColumnPlan formatting via direct UnifiedVectorFormat reads
  - id: write-sink
    resource: repo:src/storage/oracle_write.cpp::OracleWriteSinkFormatted
    title: Cross-chunk buffering, column-selective rebind, OCIDateTimeConstruct, and async double buffering
  - id: write-finalize
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::FinalizeAndCommit
    title: Final-batch OCI_COMMIT_ON_SUCCESS fusion, worker join, and statement-atomic rollback
---

# DuckDB Write Pipeline: Sink, Combine & Finalize

<!-- truth: start -->
- `OracleCatalog::PlanInsert` passes resolved `GetSchemaName()`, `GetTableName()`, and cached `OracleTableEntry::GetColumnMetadata()` into `PhysicalOracleInsert` and `OracleWriteBindData`, skipping per-`INSERT` `all_tab_columns` and `all_vec_columns` round-trips[^plan-insert][^phys-insert].
- `PrepareOracleWriteBindData` pre-computes `OracleWriteColumnPlan` per column, passes `query` directly to `PrepareOCIStatement` with zero copy, and binds temporal columns via bare `:N` placeholders using `OCIDateTimeArray` and `OCIDateTimeConstruct` instead of `TO_TIMESTAMP` SQL wrappers[^write-prepare][^write-sink].
- `PhysicalOracleInsert::Sink` formats rows in `OracleInsertLocalState` (`OracleWritePrepareChunk`) using hoisted column-kind switches and `UnifiedVectorFormat`, then stages rows in `OracleWriteSinkFormatted` with geometric `64B..65535B` buffer growth and column-selective `OCIBindByPos`/`OCIBindArrayOfStruct` rebind across a single per-statement `bind_handles` array[^phys-insert][^write-prepare][^write-sink].
- `OracleWriteGlobalState` buffers partial chunks across `Sink()` calls up to `max_batch_size` (`oracle_array_size`), activates double-buffered async execution (`submitted_batches >= 2`) with a dedicated worker `OCIError`, fuses the final batch with `OCI_COMMIT_ON_SUCCESS` in `FinalizeAndCommit` (-1 RTT per `INSERT`), and calls `chunk.SetChildCardinality(1)` in `GetDataInternal`[^phys-insert][^write-sink][^write-finalize].
<!-- truth: end -->

DuckDB runs `INSERT INTO` queries through its `PhysicalOperator` sink pipeline. When targeting an attached Oracle table, `OracleCatalog::PlanInsert` (`src/storage/oracle_schema_entry.cpp`) constructs a `PhysicalOracleInsert` (`src/storage/oracle_insert.cpp`) seeded with cached column metadata[^plan-insert][^phys-insert].

## Pipeline Architecture

```
PhysicalPlan: LogicalInsert -> PhysicalOracleInsert (with cached OracleColumnMetadata)
                                       |
    +----------------------------------+----------------------------------+
    |                                                                     |
    v                                                                     v
1. GetGlobalSinkState(context)                               2. GetLocalSinkState(context)
   - OracleWriteBindData + OracleWriteColumnPlan                - OracleInsertLocalState
   - TryResolveWriteMetadataFromCache (0 metadata RTTs)         - OracleWriteLocalState
   - PrepareOCIStatement (zero-copy SQL, bare :N binds)         - Per-thread formatted columns
   - OracleWriteGlobalState (2 buffer_sets, worker_errhp)
    |                                                                     |
    +----------------------------------+----------------------------------+
                                       |
                                       v
3. Sink(ExecutionContext, DataChunk, OperatorSinkInput)
   - OracleWritePrepareChunk -> UnifiedVectorFormat into OracleWriteLocalState
   - OracleWriteSinkFormatted (serialized by ParallelSink() == false):
     - Cross-chunk accumulation up to max_batch_size (oracle_array_size)
     - Geometric 64B..65535B EnsureColumnCapacity + column-selective OCIBind* rebind
     - Flush full buffer_sets[0|1]; async worker thread when submitted_batches >= 2
   - Returns SinkResultType::NEED_MORE_INPUT
                                       |
                                       v
4. Combine(ExecutionContext, OperatorSinkCombineInput)
   - Returns SinkCombineResultType::FINISHED
                                       |
                                       v
5. Finalize(Pipeline, Event, ClientContext, OperatorSinkFinalizeInput)
   - OracleWriteGlobalState::FinalizeAndCommit -> WaitForAsyncWorkerLocked(true)
   - Flushes final staged rows with OCI_COMMIT_ON_SUCCESS (-1 RTT)
   - Falls back to OCITransCommit only when zero staged rows remain
   - GetDataInternal sets chunk.SetChildCardinality(1)
```

## Cached Metadata & Pre-Computed Column Plans

1. **Zero-RTT Metadata Resolution**: `OracleCatalog::PlanInsert` passes `oracle_table.GetColumnMetadata()` into `PhysicalOracleInsert`, which copies it into `OracleWriteBindData::cached_column_metadata`[^plan-insert][^phys-insert]. `TryResolveWriteMetadataFromCache` resolves `oracle_types`, `bind_types`, and `charset_forms` without querying `all_tab_columns` or `all_vec_columns`.
2. **Pre-Computed `OracleWriteColumnPlan`**: `BuildOracleWriteColumnPlans` classifies every column once per `INSERT` into an `OracleWriteColumnKind` (`INT64_BINARY`, `DOUBLE_BINARY`, `DATE_BINARY`, `DATETIME_BINARY`, `DIRECT_STRING_BYTES`, `FLOAT_DECIMAL_TEXT`, `DECIMAL_TEXT`, `VECTOR_TEXT`, `GENERIC_TEXT`) along with `bind_type`, `datetime_dtype`, `charset_form`, and vector metadata[^write-prepare].
3. **Zero-Copy Statement Preparation**: `OracleWriteGlobalState` passes the generated `INSERT` `query` directly to `PrepareOCIStatement` (using `sql.c_str()`/`query.data()` without copying) and applies `OCI_ATTR_CALL_TIMEOUT`[^write-sink].

## Off-Lock Formatting & Direct `UnifiedVectorFormat` Reads

`PhysicalOracleInsert::Sink` calls `OracleWritePrepareChunk` on `OracleInsertLocalState::write_local_state` while any prior async write batch runs in the background (`ParallelSink() == false` serializes `Sink`/`Finalize` on the main sink thread; `worker_lock` coordinates only background execution)[^phys-insert][^write-prepare]. Hoisted per-column switches iterate directly over `UnifiedVectorFormat` buffers without per-row `Value` allocation on hot paths:

- **Binary Numerics & Dates**: `INT64_BINARY` (`SQLT_INT`), `DOUBLE_BINARY` (`SQLT_BDOUBLE` for `BINARY_FLOAT`/`BINARY_DOUBLE`), and `DATE_BINARY` (7-byte `OCIDate`, `SQLT_ODT`, with symmetric astronomical/historical BC year conversion and `[-4712, 9999]` range validation) copy directly into typed column arrays[^write-prepare].
- **ADR-002 Float-to-`NUMBER` Decimal Text**: `FLOAT_DECIMAL_TEXT` binds `FLOAT`/`DOUBLE` targeting Oracle `NUMBER` or `FLOAT` as `SQLT_CHR` shortest round-trip decimal text via `duckdb_fmt::format_to`, rejecting `NaN` and `Infinity`[^write-prepare].
- **Direct `DECIMAL` & `VECTOR` Formatting**: `DECIMAL_TEXT` formats `INT16`/`INT32`/`INT64`/`INT128` physical decimals directly. `VECTOR_TEXT` reads `LIST` and `ARRAY` vectors directly via `UnifiedVectorFormat` into Oracle `VECTOR` text payloads while validating dimensions and element formats[^write-prepare].
- **Binary `OCIDateTime` Binds**: `DATETIME_BINARY` stores `timestamp_t` values locally and populates pre-allocated `OCIDateTimeArray` descriptors via `OCIDateTimeConstruct` during staging (`SQLT_TIMESTAMP`, `SQLT_TIMESTAMP_TZ`, or `SQLT_TIMESTAMP_LTZ` with `"+00:00"` for zoned types)[^write-sink]. Generated SQL uses bare `:N` placeholders, removing the server-side `TO_TIMESTAMP` SQL wrapper.
- **Direct String & Blob Bytes**: `DIRECT_STRING_BYTES` reads `string_t::GetData()` and `GetSize()` directly, enforces the `65535`-byte `ub2` limit, and sets `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` with `OCI_CHARSET_AL32UTF8` for national character columns[^write-prepare][^write-sink].

## Cross-Chunk Buffering, Selective Rebind & Async Double Buffering

Inside `OracleWriteSinkFormatted` (`src/storage/oracle_write.cpp`), `OracleWriteGlobalState` owns two `OracleWriteBufferSet` instances (`buffer_sets[2]`) sized to `max_batch_size` (`OracleEffectiveArraySize(settings)`)[^write-sink]:

- **Cross-Chunk Partial Accumulation**: Small incoming `DataChunk` inputs accumulate across `Sink()` calls in `buffer_sets[active_buffer_idx]` until `staged_rows == max_batch_size` before flushing to Oracle[^write-sink].
- **Geometric Growth & Column-Selective Rebind**: Text buffers start at `64` bytes (`OracleWriteInitialBufferSize`) and grow geometrically in `EnsureColumnCapacity` up to `65535` bytes while preserving already staged rows[^write-sink]. `BindBufferSetIfNeeded` tracks per-column `needs_rebind` and re-invokes `OCIBindByPos`/`OCIBindArrayOfStruct` using a single per-statement `bind_handles` array on `OracleWriteGlobalState` only for grown columns (or when swapping buffer sets).
- **Double-Buffered Async Multi-Batch Execution**: Once `submitted_batches >= 2` on `OCI_DEFAULT` flushes, `FlushBufferSet` allocates a dedicated `worker_errhp` (`OCIHandlePtr<OCIError>`), starts `AsyncWorkerLoop`, dispatches `OCIStmtExecute` on the background thread, and flips `active_buffer_idx` so staging continues on the alternate buffer set[^write-sink]. Tables containing `OCIDateTime` columns wait for the worker before mutating shared OCI session descriptors.

## Final-Batch Commit Fusion, Rollback & Source Cardinality

`PhysicalOracleInsert::Finalize` calls `OracleWriteGlobalState::FinalizeAndCommit()`[^phys-insert][^write-finalize]:

1. **Worker Join & Error Check**: `WaitForAsyncWorkerLocked(true)` joins any in-flight background batch and rethrows any captured `worker_exception` before committing[^write-finalize].
2. **Final-Batch `OCI_COMMIT_ON_SUCCESS` Fusion**: When staged rows remain in `buffer_sets[active_buffer_idx]`, `FinalizeAndCommit` flushes that final batch synchronously with `OCI_COMMIT_ON_SUCCESS`, saving one round-trip per `INSERT` and clearing connection dirty state[^write-finalize]. Explicit `OCITransCommit` runs only when prior full batches committed nothing yet and zero staged rows remain.
3. **Statement-Atomic Rollback**: Any exception during `OracleWritePrepareChunk`, `OracleWriteSinkFormatted`, `AsyncWorkerLoop`, or `FinalizeAndCommit` invokes `RollbackUncommitted()`, which joins the worker without throwing, marks the connection unusable, and runs `OCITransRollback` so partial writes never leak into pooled connections[^phys-insert][^write-finalize]. Destructor teardown stops the worker thread via `StopAsyncWorkerNoThrow()` before rolling back or releasing `OCIDateTimeArray` and `stmthp`.
4. **Source Cardinality**: `PhysicalOracleInsert::GetDataInternal` writes the atomic `insert_count` and calls `chunk.SetChildCardinality(1)` to keep DuckDB `v2.0.1` `VectorBuffer` sizes synchronized[^phys-insert].
