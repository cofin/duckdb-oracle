---
type: Task
id: "write-pipeline-optimizer-and-parallel-scans:t03"
chapter_id: write-pipeline-optimizer-and-parallel-scans
title: "Add cached write metadata resolution, pre-computed column plans, off-lock UnifiedVectorFormat formatting, and binary OCIDateTime binds"
description: "Reuse cached OracleColumnMetadata in PrepareOracleWriteBindData, pre-compute OracleWriteColumnPlan once per statement, extract chunk formatting into OracleWritePrepareChunk using direct UnifiedVectorFormat without GetValue(), and bind TIMESTAMP/TZ/LTZ via pre-allocated OCIDateTimeArray and OCIDateTimeConstruct."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "write-pipeline-optimizer-and-parallel-scans:t01"
read_set:
  - "src/include/oracle_write.hpp:1-90"
  - "src/storage/oracle_write.cpp:33-285"
  - "src/storage/oracle_write.cpp:318-460"
  - "src/storage/oracle_write.cpp:470-565"
  - "src/storage/oracle_write.cpp:623-759"
  - "src/include/oracle_type_registry.hpp:71-92"
files:
  - src/include/oracle_write.hpp
  - src/storage/oracle_write.cpp
tests: []
estimated_loc: 245
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
last_verified_at: null
last_verified_commit: null
verification_evidence: null
created_at: 2026-12-11T01:56:26Z
updated_at: 2026-12-11T01:56:26Z
commit: d90772d
sources:
  - id: oracle-write-hdr
    resource: repo:src/include/oracle_write.hpp::OracleWriteGlobalState
    title: "Batched INSERT bind data and global state header"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteFinalize
    title: "Batched INSERT array bind and vector formatting"
  - id: type-reg
    resource: repo:src/include/oracle_type_registry.hpp::OracleColumnMetadata
    title: "Cached Oracle column metadata struct"
  - id: adr-002
    resource: repo:.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md
    title: "ADR-002: Decimal text write binding for FLOAT/DOUBLE targeting NUMBER"
tags: [oracle, write, datetime, performance, unified-vector-format]
completed_at: 2026-12-11T17:00:34Z
---

# Add cached write metadata resolution, pre-computed column plans, off-lock UnifiedVectorFormat formatting, and binary OCIDateTime binds

## Objective & Scope Boundary

Deliver the metadata, planning, off-lock formatting, and binary `OCIDateTime` write foundation in `src/include/oracle_write.hpp` and `src/storage/oracle_write.cpp`. Eliminate per-`INSERT` `all_tab_columns`/`all_vec_columns` RTTs when cached `OracleColumnMetadata` is supplied, pre-compute per-column write plans once on `OracleWriteBindData`, replace `col.GetValue()` and `vector<vector<string>>` allocations with direct `UnifiedVectorFormat` formatting inside `OracleWriteLocalState`, and bind `TIMESTAMP`/`TIMESTAMP_TZ`/`TIMESTAMP_LTZ` via `OCIDateTimeArray` + `OCIDateTimeConstruct` (removing the `TO_TIMESTAMP(...)` SQL wrapper)[^oracle-write-hdr][^oracle-write][^type-reg][^adr-002].

Out of scope: cross-chunk batching, final `OCI_COMMIT_ON_SUCCESS` fusion, selective rebind, and double-buffered async execution (owned by `t05`), and wiring `OracleInsertLocalState`/`PlanInsert` plus retiring `OracleWriteSink(...)` in `t08`. Keep `OracleWriteSink(...)` compiling temporarily as a pass-through wrapper over `OracleWritePrepareChunk` + `OracleWriteSinkFormatted` until `t08` removes it.

## Bounded Read Manifest

- `"src/include/oracle_write.hpp:1-90"`
- `"src/storage/oracle_write.cpp:33-285"`
- `"src/storage/oracle_write.cpp:318-460"`
- `"src/storage/oracle_write.cpp:470-565"`
- `"src/storage/oracle_write.cpp:623-759"`
- `"src/include/oracle_type_registry.hpp:71-92"`

## Symbol & Signature Contracts

1. In `src/include/oracle_write.hpp`:
   - Include `"oracle_type_registry.hpp"` (for `OracleColumnMetadata`) and keep `cpp-code` ordering (`public:` -> `protected:` -> `private:`, preserving RAII member destruction order: `connection` before `column_buffers` and `stmthp`).
   - Add column plan types:
     ```cpp
     enum class OracleWriteColumnKind : uint8_t {
         INT64_BINARY,
         DOUBLE_BINARY,
         DATE_BINARY,
         DATETIME_BINARY,
         DIRECT_STRING_BYTES,
         FLOAT_DECIMAL_TEXT,
         DECIMAL_TEXT,
         VECTOR_TEXT,
         GENERIC_TEXT
     };

     struct OracleWriteColumnPlan {
         OracleWriteColumnKind kind = OracleWriteColumnKind::GENERIC_TEXT;
         ub2 bind_type = SQLT_CHR;
         ub4 datetime_dtype = 0;
         ub1 charset_form = SQLCS_IMPLICIT;
         bool is_vector = false;
         bool vector_is_float64 = false;
         idx_t vector_expected_dim = 0;
         bool vector_unsupported_format = false;
     };
     ```
   - Extend `OracleWriteBindData` with:
     - `vector<OracleColumnMetadata> cached_column_metadata;`
     - `vector<OracleWriteColumnPlan> column_plans;`
   - Add off-lock formatted chunk structures:
     ```cpp
     struct OracleFormattedColumn {
         OracleWriteColumnKind kind = OracleWriteColumnKind::GENERIC_TEXT;
         vector<sb2> indicators;
         vector<int64_t> int_values;
         vector<double> double_values;
         vector<OCIDate> date_values;
         vector<timestamp_t> timestamp_values;
         vector<char> bytes;
         vector<uint32_t> byte_offsets;
         vector<ub2> lengths;
         size_t max_len = 0;
     };

     struct OracleWriteLocalState {
         vector<UnifiedVectorFormat> unified_formats;
         vector<OracleFormattedColumn> columns;
         idx_t row_count = 0;
     };
     ```
   - Extend `OracleWriteColumnBuffer` with `OCIDateTimeArray datetime_values;` (from Chapter 1's `src/include/oracle_utils.hpp`) and `bool needs_rebind = true;`.
   - Declare public functions:
     ```cpp
     void OracleWritePrepareChunk(ClientContext &context, const OracleWriteBindData &bind_data,
                                  OracleWriteLocalState &lstate, DataChunk &input);
     void OracleWriteSinkFormatted(ExecutionContext &context, OracleWriteBindData &bind_data,
                                   OracleWriteGlobalState &gstate, OracleWriteLocalState &lstate);
     ```
   - Add `void SinkFormatted(const OracleWriteBindData &bind_data, const OracleWriteLocalState &lstate);` on `OracleWriteGlobalState`, have `OracleWriteSinkFormatted` check `RejectOracleWriteInExplicitTransaction(context.client)` and wrap `gstate.SinkFormatted(bind_data, lstate)` in `try { ... } catch (...) { gstate.RollbackUncommitted(); throw; }`, and keep `OracleWriteSink(...)` calling `OracleWritePrepareChunk` + `OracleWriteSinkFormatted` using a temporary `OracleWriteLocalState` until `t08` switches `PhysicalOracleInsert` directly and retires `OracleWriteSink`.
2. In `src/storage/oracle_write.cpp`:
   - Include `"oracle_write.hpp"` first per `cpp-code`; confine all file-private helpers inside `namespace { ... }`.
   - **Cached metadata resolution (`TryResolveWriteMetadataFromCache`)**:
     - Called in `PrepareOracleWriteBindData` immediately AFTER resizing `data.oracle_types`, `data.bind_types`, and `data.charset_forms` to `data.column_names.size()` when `!data.cached_column_metadata.empty()`.
     - Build exact-name and unambiguous uppercase lookup tables over `data.cached_column_metadata` (throwing `BinderException` on ambiguous case-folded target column name, matching `ResolveOracleWriteTargetMetadata`).
     - If every column in `data.column_names` resolves, call `auto decision = OracleTypeRegistry::ResolveWrite(cached.decision, data.column_types[i]);` (using `t01`'s decision overload so `NUMBER(p, 0)` -> `SQLT_INT`, `DATE` -> `SQLT_ODT`, `TIMESTAMP*` -> `SQLT_TIMESTAMP*`, `BINARY_FLOAT`/`BINARY_DOUBLE` -> `SQLT_BDOUBLE`, ADR-002 `FLOAT`/`DOUBLE` -> `SQLT_CHR`, and `charset_form` remain exact without losing `precision`/`scale`/`type_owner`), validate via `ValidateSupported(decision, meta_for_err)` (populating `schema_name`, `table_name`, `column_name`, `oracle_data_type` for error diagnostics), populate `data.column_names[i] = cached.column_name`, `data.oracle_types[i] = cached.oracle_data_type`, `data.bind_types[i] = decision.write_bind_type`, and `data.charset_forms[i] = decision.charset_form`, and skip `ResolveOracleWriteTargetMetadata(data)`.
     - Inside `ResolveOracleWriteTargetMetadata`, emit exact `owner = :1` / `table_name = :2` predicates whenever identifiers are already uppercase to avoid `OR-EXPANSION` on fallback queries.
   - **Pre-computed `BuildOracleWriteColumnPlans(OracleWriteBindData &data)`**:
     - Run once at the end of `PrepareOracleWriteBindData`:
       - `SQLT_INT` -> `INT64_BINARY`
       - `SQLT_BDOUBLE` -> `DOUBLE_BINARY`
       - `SQLT_ODT` -> `DATE_BINARY`
       - `SQLT_TIMESTAMP` -> `DATETIME_BINARY` (`datetime_dtype = OCI_DTYPE_TIMESTAMP`)
       - `SQLT_TIMESTAMP_TZ` -> `DATETIME_BINARY` (`datetime_dtype = OCI_DTYPE_TIMESTAMP_TZ`)
       - `SQLT_TIMESTAMP_LTZ` -> `DATETIME_BINARY` (`datetime_dtype = OCI_DTYPE_TIMESTAMP_LTZ`)
       - `IsOracleVectorType(oracle_type)` -> `VECTOR_TEXT` with pre-parsed `vector_is_float64`, `vector_expected_dim`, `vector_unsupported_format`
       - `(col_type == VARCHAR || col_type == BLOB)` -> `DIRECT_STRING_BYTES`
       - `(col_type == FLOAT || col_type == DOUBLE)` -> `FLOAT_DECIMAL_TEXT` (ADR-002)
       - `col_type == DECIMAL` -> `DECIMAL_TEXT`
       - Everything else -> `GENERIC_TEXT`
   - **SQL Placeholder (`OracleWritePlaceholderSQL`)**:
     - Return `placeholder` (`:N`) directly when `bind_type == SQLT_ODT || bind_type == SQLT_TIMESTAMP || bind_type == SQLT_TIMESTAMP_TZ || bind_type == SQLT_TIMESTAMP_LTZ`, removing `TO_TIMESTAMP(...)` for binary timestamp binds.
   - **Zero-copy prepare**: pass `query` directly into `PrepareOCIStatement` (using `query.data()` with zero temporary copy).
   - **Hoisted off-lock formatting (`OracleWritePrepareChunk`)**:
     - Dispatch once per column on `plan.kind` and `col.GetType().id()` outside the row loop:
       - `INT64_BINARY`: flat `UnifiedVectorFormat` read across `TINYINT`/`SMALLINT`/`INTEGER`/`BIGINT`/`UTINYINT`/`USMALLINT`/`UINTEGER` into `int_values`.
       - `DOUBLE_BINARY`: flat `UnifiedVectorFormat` read across `FLOAT`/`DOUBLE` into `double_values`.
       - `DATE_BINARY`: convert `DATE`/`TIMESTAMP`/`TIMESTAMP_TZ`/`TIMESTAMP_SEC`/`TIMESTAMP_MS`/`TIMESTAMP_NS` directly via `UnifiedVectorFormat` into `OCIDate`, throwing `InvalidInputException` on non-finite values.
       - `DATETIME_BINARY`: convert `DATE`/`TIMESTAMP`/`TIMESTAMP_TZ`/`TIMESTAMP_SEC`/`TIMESTAMP_MS`/`TIMESTAMP_NS` directly into `timestamp_t` (for `DATE`, convert via `Timestamp::FromDatetime(date, dtime_t(0))`; for `TIMESTAMP_SEC`/`MS`/`NS`, scale to microseconds with `IsFinite()` check) and throw `InvalidInputException` on non-finite values.
       - `DIRECT_STRING_BYTES`: copy non-NULL `string_t` bytes into flat `bytes`/`byte_offsets`/`lengths` checking `<= 65535B`.
       - `FLOAT_DECIMAL_TEXT`: format finite `float`/`double` via `duckdb_fmt::memory_buffer` + `duckdb_fmt::format_to(std::back_inserter(buf), "{}", val)` into flat `bytes`, rejecting `NaN`/`Infinity` with existing ADR-002 message[^adr-002].
       - `DECIMAL_TEXT`: dispatch `col.GetType().InternalType()` (`INT16`/`INT32`/`INT64`/`INT128`) outside the row loop and format directly via `Decimal::ToString(raw_val, width, scale)` into flat `bytes` with zero `Value` boxing.
       - `VECTOR_TEXT`: validate `!plan.vector_unsupported_format`; for `LIST`/`ARRAY`, read `ListVector::GetChild(col)` / `ArrayVector::GetChild(col)` (non-deprecated DuckDB `v2.0.1` APIs; never `GetEntry`) via `UnifiedVectorFormat` (`FLOAT`/`DOUBLE`/integral child dispatch hoisted outside row loop), reject NULL/non-finite elements and dimension mismatch against `plan.vector_expected_dim`, and format directly into `duckdb_fmt::memory_buffer` -> flat `bytes` (zero `Value` boxing); fall back to `NormalizeOracleVectorString` only when input column is `VARCHAR`.
       - `GENERIC_TEXT`: fast paths for `BOOLEAN`/`HUGEINT`/`UHUGEINT`/`UUID`/`TIME`, fallback `col.GetValue(i).ToString()` only for remaining types, appending into flat `bytes` with `<= 65535B` check.
   - **Binary `OCIDateTime` binding in `OracleWriteGlobalState::SinkFormatted`**:
     - Allocate `col_buf.datetime_values.Allocate(ctx->envhp, ctx->errhp, plan.datetime_dtype, max_batch_size)` once per `DATETIME_BINARY` column and bind `OCIBindByPos(..., col_buf.datetime_values.Data(), static_cast<sb4>(sizeof(OCIDateTime *)), plan.bind_type, ...)` with `OCIBindArrayOfStruct(..., sizeof(OCIDateTime *), sizeof(sb2), sizeof(ub2), 0)`.
     - Populate each non-NULL row via `OCIDateTimeConstruct(ctx->authp, ctx->errhp, dt, static_cast<sb2>(year), static_cast<ub1>(month), static_cast<ub1>(day), static_cast<ub1>(hour), static_cast<ub1>(min), static_cast<ub1>(sec), static_cast<ub4>(micros) * 1000U, tz_ptr, tz_len)`, passing `reinterpret_cast<const OraText *>("+00:00")` (`len = 6`, zero `const_cast` per `clang-tidy`) for `SQLT_TIMESTAMP_TZ` and `SQLT_TIMESTAMP_LTZ` and `(nullptr, 0)` for `SQLT_TIMESTAMP`, and setting `lengths[i] = static_cast<ub2>(sizeof(OCIDateTime *))`.
     - Include `col_buf.datetime_values.Size() * sizeof(OCIDateTime *)` in `OracleDebugRecordWriteBufferBytes`.

## Edge Cases & Error Semantics

- Non-finite `DATE`, `TIMESTAMP`, `TIMESTAMP_TZ`, `TIMESTAMP_SEC`/`MS`/`NS` values throw `InvalidInputException` inside `OracleWritePrepareChunk` before acquiring `sink_lock` or mutating OCI state.
- `NaN`/`Infinity` writing to Oracle `NUMBER`/`FLOAT` throws `"Oracle write value for column '%s' cannot bind NaN or Infinity to %s"` (ADR-002), while `BINARY_FLOAT`/`BINARY_DOUBLE` continues accepting `NaN`/`Infinity` via `SQLT_BDOUBLE`.
- `VECTOR` NULL child elements, non-finite elements, unsupported `INT8`/`BINARY` targets, and dimension mismatches preserve the exact `"Invalid Oracle VECTOR value for column \"%s\" (target %s): ..."` error format.
- `NCHAR`/`NVARCHAR2`/`NCLOB` text binds preserve Chapter 1/`encoding-reliability-and-cleanup`'s `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = OCI_CHARSET_AL32UTF8`.
- `OCIDateTimeArray` inside `column_buffers` is declared AFTER `connection` so descriptors are freed while `envhp` is alive.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Zero warnings/errors from `clang-format` and `clang-tidy` |
| Offline unit suite | `make test-unit` | All offline unit tests pass without Instant Client installed |
| Binary `TIMESTAMP`/`TZ`/`LTZ` write | Microsecond and pre-1970 timestamps under `TZ=America/New_York` | Exact UTC round-trip without `TO_TIMESTAMP` SQL wrapper (verified live in Chapter 3) |
| Cached `PlanInsert` metadata | `INSERT INTO ora.tbl` on attached table | Skips `all_tab_columns` / `all_vec_columns` RTT (wired in `t08`, verified live in Chapter 3) |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_write.hpp src/storage/oracle_write.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [x] `PrepareOracleWriteBindData` resolves write metadata from `cached_column_metadata` with zero Oracle RTTs when complete, and pre-computes `OracleWriteBindData::column_plans`.
- [x] `OracleWritePrepareChunk` formats all common DuckDB column types (`INT`, `FLOAT`/`DOUBLE`, `DECIMAL`, `DATE`, `TIMESTAMP*`, `VARCHAR`, `BLOB`, `VECTOR` `LIST`/`ARRAY`) via hoisted `UnifiedVectorFormat` loops into flat buffers without per-row `GetValue()` or `vector<vector<string>>` allocations.
- [x] `TIMESTAMP`/`TIMESTAMP_TZ`/`TIMESTAMP_LTZ` bind natively via `OCIDateTimeArray` + `OCIDateTimeConstruct` (with `ctx->authp` and `"+00:00"` for TZ/LTZ) and drop the `TO_TIMESTAMP` SQL wrapper.
- [x] ADR-002 `FLOAT`/`DOUBLE` -> `NUMBER` shortest decimal text writes and `NCHAR` charset attributes remain intact.
- [x] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verified with `clang-format --dry-run --Werror src/include/oracle_write.hpp src/storage/oracle_write.cpp`, `CCACHE_DISABLE=1 make tidy-check` (all 16 files, zero warnings/errors), `CCACHE_DISABLE=1 make release`, and `make test-unit` (17 passed, 0 skipped).
- Offline sandbox caveats: `make lint`'s `format-check` target invokes DuckDB's `format_venv` pip install for `black==24.*` which cannot reach PyPI offline (used `clang-format --dry-run --Werror ... && make tidy-check` per `AGENTS.md`), and `CCACHE_DISABLE=1` was required because `~/.cache/ccache` is read-only in the sandbox.
- Live Oracle 23ai round-trip verification for binary `OCIDateTime` writes (microsecond and pre-1970 timestamps under `TZ=America/New_York`) and cached `PlanInsert` zero-RTT metadata is deferred to Chapter 3 / `t08` wiring per the worksheet test blueprint.
