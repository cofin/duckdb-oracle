---
type: Task
id: "backport-and-release-v156:t07"
chapter_id: backport-and-release-v156
title: "Backport 64-row metadata fetch, oracle_execute statement cache, and zero-RTT attached table bind to v1.5.6"
description: "Migrate QueryWithStringBinds to SQLT_CHR, SQLCS_NCHAR, 64-row array fetch, and PrepareOCIStatement; migrate OracleExecuteFunction to PrepareOCIStatement with OCI_STRLS_CACHE_DELETE and OracleDebugEnabled; and eliminate the redundant OCI_DESCRIBE_ONLY round-trip in OracleTableEntry::GetScanFunction using DuckDB v1.5.6 APIs."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: characterization
depends_on:
  - "backport-and-release-v156:t02"
  - "backport-and-release-v156:t03"
  - "backport-and-release-v156:t04"
  - "backport-and-release-v156:t05"
  - "backport-and-release-v156:t06"
read_set:
  - "src/include/oracle_connection_resolver.hpp:1-24"
  - "src/oracle_connection.cpp:1-135"
  - "src/oracle_functions.cpp:1-262"
  - "src/storage/oracle_table_entry.cpp:70-331"
files:
  - src/oracle_connection.cpp
  - src/oracle_functions.cpp
  - src/storage/oracle_table_entry.cpp
tests: []
estimated_loc: 190
plan_revision: 1
plan_commit: db141fb
state_revision: 1
claimed_by: null
claimed_at: null
blocked_reason: null
unblock_condition: null
next_step: null
created_at: 2026-12-11T02:40:00Z
commit: null
tags: [backport, cpp11, metadata, table-entry, performance]
sources:
  - id: oracle-conn
    resource: "repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds"
    title: "Metadata query execution and fetch loop"
  - id: oracle-funcs
    resource: "repo:src/oracle_functions.cpp::OracleExecuteFunction"
    title: "Direct DDL/DML execution and utility functions"
  - id: table-entry
    resource: "repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction"
    title: "Attached table metadata hydration and scan binding"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch metadata fetch, execute, and zero-RTT attached bind contracts"
---

# Backport 64-row metadata fetch, oracle_execute statement cache, and zero-RTT attached table bind to v1.5.6

## Objective & Scope Boundary

Port the three remaining non-write OCI callers onto `feat/duckdb-v1.5.6` using C++11 and DuckDB `v1.5.6` APIs: `OracleConnection::QueryWithStringBinds` (64-row array fetch, `SQLT_CHR`, `SQLCS_NCHAR`, `SQLT_JSON`/`SQLT_VEC` 65535B cap, `PrepareOCIStatement`), `OracleExecuteFunction` (`PrepareOCIStatement(..., OCI_STRLS_CACHE_DELETE)` + `OracleDebugEnabled()`), and `OracleTableEntry::GetScanFunction` (zero-RTT `OracleBindData` construction from persisted `OracleColumnMetadata`)[^oracle-conn][^oracle-funcs][^table-entry][^encoding-spec].

Out of scope for this task:
- Do not add DuckDB `v2.0`-only `tf.get_bind_info` or `tf.get_table_entry` callbacks to `OracleTableEntry::GetScanFunction`.
- Do not remove `OracleBindInternal` declaration from `oracle_table_function.hpp` (keeping the v1.5.6 backport surgical).

## Bounded Read Manifest

- `src/include/oracle_connection_resolver.hpp:1-24`
- `src/oracle_connection.cpp:1-135`
- `src/oracle_functions.cpp:1-262`
- `src/storage/oracle_table_entry.cpp:70-331`

## Symbol & Signature Contracts

1. **`src/oracle_connection.cpp` (C++11)**:
   - Prepare metadata statements with `PrepareOCIStatement(ctx->svchp, ctx->errhp, query, ...)`.
   - Read `OCI_ATTR_CHARSET_FORM` (`ub1`, falling back to `SQLCS_IMPLICIT` when `OCIAttrGet != OCI_SUCCESS`), `OCI_ATTR_CHAR_SIZE` (`ub2`), and `OCI_ATTR_DATA_SIZE` (`ub2`) on described metadata columns; cap `SQLT_CLOB`/`SQLT_BLOB`/`SQLT_LNG`/`SQLT_LBI`/`SQLT_LVC`/`SQLT_JSON`/`SQLT_VEC` at `65535` bytes, size `SQLT_BIN` at `MaxValue(data_size * 2, 64)` for hex expansion, and size text columns via `ComputeOracleFetchBufferSize`; refresh `OCI_ATTR_CALL_TIMEOUT`, `OCI_ATTR_PREFETCH_ROWS = 256`, and `OCI_ATTR_PREFETCH_MEMORY = 0` after prepare.
   - Define metadata columns using `SQLT_CHR` (setting `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873` when `charset_form == SQLCS_NCHAR`), configure `64`-row `OCIDefineArrayOfStruct` buffers, fetch `64` rows per `OCIStmtFetch2`, extract exact `(ptr, return_lens[r])` bytes without trailing-NUL stripping, and process any final partial batch (`OCI_ATTR_ROWS_FETCHED`) before breaking on `OCI_NO_DATA`.
2. **`src/oracle_functions.cpp` (C++11)**:
   - Replace `AllocateOCIStatement` + `OCIStmtPrepare` in `OracleExecuteFunction` with `PrepareOCIStatement(ctx->svchp, ctx->errhp, sql, ..., OCI_STRLS_CACHE_DELETE)` so one-off DDL/DML does not pollute the session statement cache; refresh `OCI_ATTR_CALL_TIMEOUT` (including `0`).
   - Replace all 3 `getenv("ORACLE_DEBUG")` calls with `OracleDebugEnabled()`.
3. **`src/storage/oracle_table_entry.cpp` (DuckDB `v1.5.6` + C++11)**:
   - Persist `data_length`, `char_length`, and `charset_form` onto `OracleColumnMetadata` inside `LoadColumns()` (reading `DATA_LENGTH`, `CHAR_LENGTH` from `ALL_TAB_COLUMNS` and `decision.charset_form`).
   - In `OracleTableEntry::GetScanFunction()`: call `ResolveOracleConnection(context, state->connection_string, state.get(), false, "oracle_scan")` and `state->GetVersionInfo()`, then populate every `OracleBindData` field directly (`connection_string`, `wallet_path`, `settings`, `base_query`, `query`, `direct_from_sql`, `direct_select_list_sql`, `column_names`, `original_names`, `original_types`, `converted_select_exprs`, `oracle_type_names`, `pushdown_eligible = meta.decision.pushdown_eligible && !rewrites`, `charset_forms = rewrites ? SQLCS_IMPLICIT : meta.charset_form`, and `oci_sizes` via 4-argument `ComputeOracleFetchBufferSize`) without calling `OracleBindInternal()` or opening an `OCI_DESCRIBE_ONLY` round-trip (omitting v2.0 `table_entry` and `estimated_rows`).
   - **DuckDB `v1.5.6` APIs**: Preserve `KeywordHelper::WriteQuoted(..., '"')`, `col.Name()` directly (not `.GetIdentifierName()`), and omit `tf.get_bind_info`/`tf.get_table_entry`.

## Edge Cases & Error Semantics

- **Final partial batch in `QueryWithStringBinds`**: When `OCIStmtFetch2` returns `OCI_NO_DATA`, still query `OCI_ATTR_ROWS_FETCHED` (`ub4`) and append those `rows_fetched` rows before exiting the fetch loop.
- **Empty `OracleColumnMetadata` fallback**: Keep column metadata hydrated from `LoadColumns()` in `OracleTableEntry::Create` so `GetScanFunction` always has complete sizing and `charset_form` arrays.

## Public-Seam Test Blueprint

- Verify `make release && make lint && make test-unit` compiles cleanly and `grep` confirms zero `getenv("ORACLE_DEBUG")` or `AllocateOCIStatement` remain in these three files.
- Live metadata, DDL execute, and attached table scan coverage runs in `t15` via `make integration`.

## Verification

```bash
make release
make lint
make test-unit
python3 -c '
import pathlib
for p in ("src/oracle_connection.cpp", "src/oracle_functions.cpp", "src/storage/oracle_table_entry.cpp"):
    txt = pathlib.Path(p).read_text()
    assert "getenv(\"ORACLE_DEBUG\")" not in txt, p
    assert "AllocateOCIStatement" not in txt, p
    assert "WriteQuotedAndEscaped" not in txt, p
assert "OracleBindInternal" not in pathlib.Path("src/storage/oracle_table_entry.cpp").read_text()
print("v1.5.6 metadata, execute, and table_entry verified")
'
```

## Acceptance Criteria

- [ ] `QueryWithStringBinds` batch-fetches `64` rows via `SQLT_CHR`, `SQLCS_NCHAR`, `65535`B JSON/VECTOR caps, and `PrepareOCIStatement`, preserving partial final batches on `OCI_NO_DATA`.
- [ ] `OracleExecuteFunction` uses `PrepareOCIStatement(..., OCI_STRLS_CACHE_DELETE)` and `OracleDebugEnabled()`.
- [ ] `OracleTableEntry::GetScanFunction` builds `OracleBindData` with zero `OCI_DESCRIBE_ONLY` round-trips using DuckDB `v1.5.6` APIs, and `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verify `ALL_TAB_COLUMNS` query in `LoadColumns()` already selects or appends `DATA_LENGTH`, `CHAR_LENGTH`, and `CHAR_USED` so `ComputeOracleFetchBufferSize` has exact column dimensions on attached tables.
