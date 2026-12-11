---
type: Task
id: "backport-and-release-v156:t06"
chapter_id: backport-and-release-v156
title: "Backport scan SQLT_CHR/SQLCS_NCHAR defines, OracleBindData::Equals, and PrepareOCIStatement to v1.5.6"
description: "Migrate src/oracle_scan.cpp, src/include/oracle_table_function.hpp, and src/include/oracle_settings.hpp on feat/duckdb-v1.5.6 to SQLT_CHR, SQLCS_NCHAR, ComputeOracleFetchBufferSize, PopulateOracleOutputColumn, OCIStmtPtr + PrepareOCIStatement, OracleDebugEnabled, and full OracleBindData::Equals using DuckDB v1.5.6 APIs."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: regression_tdd
depends_on:
  - "backport-and-release-v156:t02"
  - "backport-and-release-v156:t03"
  - "backport-and-release-v156:t04"
  - "backport-and-release-v156:t05"
read_set:
  - "src/include/oracle_settings.hpp:1-74"
  - "src/include/oracle_table_function.hpp:1-97"
  - "src/oracle_scan.cpp:60-759"
files:
  - src/include/oracle_settings.hpp
  - src/include/oracle_table_function.hpp
  - src/oracle_scan.cpp
tests: []
estimated_loc: 210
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
tags: [backport, cpp11, scan, encoding, nchar, performance]
sources:
  - id: settings-hdr
    resource: "repo:src/include/oracle_settings.hpp::OracleSettings"
    title: "OracleSettings struct header"
  - id: table-func-hdr
    resource: "repo:src/include/oracle_table_function.hpp::OracleBindData"
    title: "OracleBindData and OracleScanState definitions"
  - id: oracle-scan
    resource: "repo:src/oracle_scan.cpp::OracleInitGlobal"
    title: "Scan bind, define setup, and fetch loop"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch scan encoding and performance contracts"
---

# Backport scan SQLT_CHR/SQLCS_NCHAR defines, OracleBindData::Equals, and PrepareOCIStatement to v1.5.6

## Objective & Scope Boundary

Migrate the DuckDB `v1.5.6` scan path (`src/include/oracle_settings.hpp`, `src/include/oracle_table_function.hpp`, `src/oracle_scan.cpp`) to `SQLT_CHR` + `SQLCS_NCHAR` defines, `ComputeOracleFetchBufferSize` buffer sizing, hoisted `PopulateOracleOutputColumn`, `OCIStmtPtr` + `PrepareOCIStatement`, `OracleDebugEnabled()`, full `OracleBindData::Equals`, and removal of `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` and dead `TO_CHAR` pushdown checks[^settings-hdr][^table-func-hdr][^oracle-scan][^encoding-spec].

Out of scope for this task:
- Do not add DuckDB `v2.0`-only `OracleGetBindInfo` or `OracleGetTableEntry` callbacks.
- Do not edit `src/storage/oracle_table_entry.cpp` (`t07`) or `src/oracle_type_conversion.cpp` (`t10`).

## Bounded Read Manifest

- `src/include/oracle_settings.hpp:1-74`
- `src/include/oracle_table_function.hpp:1-97`
- `src/oracle_scan.cpp:60-759`

## Symbol & Signature Contracts

1. **`src/include/oracle_settings.hpp`**:
   - Add `bool operator==(const OracleSettings &other) const` comparing all `OracleSettings` fields (C++11 explicit field comparisons, no C++20 `= default`).
2. **`src/include/oracle_table_function.hpp`**:
   - Add `vector<ub1> charset_forms;` to `OracleBindData` (copied in `Copy()` and compared in `Equals()`).
   - Keep `conn_handle` declared before `stmt` (migrating `OracleScanState::stmt` from `std::shared_ptr<OCIStmt>` to `OCIStmtPtr` via `PrepareOCIStatement`) so statement teardown always precedes connection return.
3. **`src/oracle_scan.cpp` (DuckDB `v1.5.6` + C++11)**:
   - Update `OracleBindData::Equals()` to compare `connection_string`, `wallet_path`, `base_query`, `query`, `direct_from_sql`, `direct_select_list_sql`, `pushdown_clauses`, `charset_forms`, and `settings`.
   - In `OracleBindInternal()`:
     - Prepare describe statement via `PrepareOCIStatement`; read `OCI_ATTR_CHARSET_FORM` (`ub1`, falling back to `SQLCS_IMPLICIT` when `OCIAttrGet != OCI_SUCCESS`) alongside `OCI_ATTR_CHAR_SIZE` and `OCI_ATTR_DATA_SIZE`.
     - Populate `type_metadata.charset_form`, store `rewrites ? SQLCS_IMPLICIT : decision.charset_form` in `result->charset_forms`, and compute `oci_sizes` via 4-argument `ComputeOracleFetchBufferSize(...)`.
     - Remove `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` / `#endif` guard around `OCI_ATTR_VECTOR_DATA_FORMAT` attribute query.
   - In `OracleQueryBind()`: remove the dead `StringUtil::Contains(..., "TO_CHAR")` check.
   - In `OracleInitGlobal()`:
     - Prepare cursor statement via `PrepareOCIStatement` and refresh `OCI_ATTR_CALL_TIMEOUT` (including `0`), `OCI_ATTR_PREFETCH_ROWS`, and `OCI_ATTR_PREFETCH_MEMORY` (unconditionally including `0`) on the prepared handle.
     - Read final bounded byte sizes directly via `MinValue<ub4>(bind.oci_sizes[bind_col_idx], NumericLimits<ub2>::Maximum())`, removing the legacy `* 4` scaling and `4000`-byte floor.
     - Switch text `OCIDefineByPos` calls from `SQLT_STR` to `SQLT_CHR` (including dummy count define if text); for any text column with `charset_form == SQLCS_NCHAR`, call `OCIAttrSet(..., OCI_ATTR_CHARSET_FORM, &csform, 0, ...)` BEFORE `OCIAttrSet(..., OCI_ATTR_CHARSET_ID, &csid, 0, ...)` with `csid = OCI_CHARSET_AL32UTF8`.
   - In `OracleQueryFunction()`:
     - Replace per-row `SetOracleOutputValue` calls with per-column `PopulateOracleOutputColumn(...)` using `output.SetCardinality(rows_fetched)` (DuckDB `v1.5.6` API, never `SetChildCardinality`).
   - Replace all 5 `getenv("ORACLE_DEBUG")` call sites in `src/oracle_scan.cpp` with `OracleDebugEnabled()`.
   - **Preserve DuckDB `v1.5.6` APIs**: keep `KeywordHelper::WriteQuoted(..., '"')`, `Timestamp::IsFinite(parsed_ts)`, `output.SetCardinality(...)`, and `FlatVector::GetData<T>`.

## Edge Cases & Error Semantics

- **Attribute order on `NCHAR`/`NVARCHAR2`/`NCLOB` defines**: Always set `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` (`ub1`, size `0`) BEFORE `OCI_ATTR_CHARSET_ID = 873` (`ub2`, size `0`).
- **Atomic `SQLT_CHR` + `PopulateOracleOutputColumn` switch**: Switching defines to `SQLT_CHR` and extraction to exact-length `PopulateOracleOutputColumn` in one commit prevents off-by-one trailing NUL mismatches.
- **Statement handle teardown**: Never call `OCIHandleFree` on `OCIStmtPtr` / `PrepareOCIStatement` handles.

## Public-Seam Test Blueprint

- Offline check: `make release && make lint && make test-unit` and verify zero `getenv("ORACLE_DEBUG")` or `SQLT_STR` remain in `src/oracle_scan.cpp`.
- Live UTF-8, `NCHAR`, `VARCHAR2(1000 CHAR)`, and `BLOB` scan tests are backported in `t11` and verified in `t15`.

## Verification

```bash
make release
make lint
make test-unit
python3 -c '
import pathlib
txt = pathlib.Path("src/oracle_scan.cpp").read_text()
assert "getenv(\"ORACLE_DEBUG\")" not in txt
assert "SQLT_STR" not in txt
assert "SetChildCardinality" not in txt
assert "WriteQuotedAndEscaped" not in txt
print("v1.5.6 oracle_scan.cpp verified")
'
```

## Acceptance Criteria

- [ ] `OracleSettings::operator==` and full `OracleBindData::Equals` are implemented in C++11.
- [ ] `src/oracle_scan.cpp` uses `SQLT_CHR`, `SQLCS_NCHAR`, `ComputeOracleFetchBufferSize` (removing `* 4` and the `4000`-byte floor), `PopulateOracleOutputColumn`, `OCIStmtPtr` + `PrepareOCIStatement` (refreshing `OCI_ATTR_PREFETCH_MEMORY` including `0`), and `OracleDebugEnabled()`, and removes `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` and the dead `TO_CHAR` check.
- [ ] DuckDB `v1.5.6` APIs (`WriteQuoted`, `Timestamp::IsFinite`, `output.SetCardinality`) are preserved, and `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Removing `#ifdef OCI_ATTR_VECTOR_DATA_FORMAT` here unblocks deleting the duplicate `#define` in `t09` without disabling `SQLT_VEC` format detection.
