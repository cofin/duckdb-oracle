---
type: Task
id: "backport-and-release-v156:t04"
chapter_id: backport-and-release-v156
title: "Backport binary-safe ReadOracleString and hoisted PopulateOracleOutputColumn with v1.5.6 FlatVector APIs"
description: "Fix trailing-0x00 BLOB/RAW/LONG RAW truncation and implement hoisted PopulateOracleOutputColumn with direct TryDecimalStringCast in src/oracle_type_conversion.* using DuckDB v1.5.6 FlatVector::GetData and C++11."
worksheet_format: full
status: draft
state: pending
priority: P1
verification_strategy: regression_tdd
depends_on:
  - "backport-and-release-v156:t01"
read_set:
  - "src/include/oracle_type_conversion.hpp:1-31"
  - "src/oracle_type_conversion.cpp:1-254"
files:
  - src/include/oracle_type_conversion.hpp
  - src/oracle_type_conversion.cpp
tests: []
estimated_loc: 195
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
tags: [backport, cpp11, blob, conversion, performance]
sources:
  - id: type-conv-hdr
    resource: "repo:src/include/oracle_type_conversion.hpp::SetOracleOutputValue"
    title: "Oracle output conversion header"
  - id: type-conv
    resource: "repo:src/oracle_type_conversion.cpp::SetOracleOutputValue"
    title: "OCI buffer slicing and DuckDB vector population"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch binary preservation and hoisted conversion contracts"
---

# Backport binary-safe ReadOracleString and hoisted PopulateOracleOutputColumn with v1.5.6 FlatVector APIs

## Objective & Scope Boundary

Fix silent trailing-`0x00` truncation on `BLOB`/`RAW`/`LONG RAW` (`SQLT_BIN`) and port the hoisted `PopulateOracleOutputColumn()` batch converter (including zero-allocation direct `TryDecimalStringCast` parsing into flat DuckDB vectors) to `feat/duckdb-v1.5.6` using DuckDB `v1.5.6` `FlatVector::GetData<T>` and C++11[^type-conv-hdr][^type-conv][^encoding-spec].

Out of scope for this task:
- Keep `SetOracleOutputValue()` compiling as a legacy wrapper (with `BLOB` already exact-length and non-BLOB legacy `SQLT_STR` preserving temporary trailing-`'\0'` stripping) until `t06` switches `src/oracle_scan.cpp` to `SQLT_CHR` + `PopulateOracleOutputColumn()`, after which `t10` retires `SetOracleOutputValue()`.

## Bounded Read Manifest

- `src/include/oracle_type_conversion.hpp:1-31`
- `src/oracle_type_conversion.cpp:1-254`

## Symbol & Signature Contracts

1. **`src/include/oracle_type_conversion.hpp` (C++11)**:
   - Declare:
     ```cpp
     void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, idx_t row_count, const char *col_buf,
                                     ub4 element_size, const vector<sb2> &indicators, const vector<ub2> &return_lens,
                                     const LogicalType &target_type, const string &column_name,
                                     const string &oracle_type);
     ```
   - Retain `OracleConversionContext` and `SetOracleOutputValue` declarations temporarily until `t10`.
2. **`src/oracle_type_conversion.cpp` (DuckDB `v1.5.6` + C++11)**:
   - Include `"duckdb/common/operator/decimal_cast_operators.hpp"` (verified present in DuckDB `v1.5.6`).
   - Use exact `(data, length)` bytes without trailing-`'\0'` stripping in `ReadOracleString` / `RawSlice` for `PopulateOracleOutputColumn` and `SetOracleOutputValue`'s `LogicalTypeId::BLOB` branch (`StringVector::AddStringOrBlob(output_vector, data, length)`).
   - Hoist `switch (target_type.id())` outside the `for (idx_t row = 0; row < row_count; row++)` loop inside `PopulateOracleOutputColumn`, handling `indicators[row] == -1` via `FlatVector::SetNull(output_vector, row, true)` and checking truncation (`indicators[row] == -2 || indicators[row] > 0`).
   - Parse `LogicalTypeId::DECIMAL` directly into `FlatVector::GetData<int16_t/int32_t/int64_t/hugeint_t>(output_vector)` via `TryDecimalStringCast` (zero per-row `std::string` or `Value` heap allocations).
   - **DuckDB `v1.5.6` API requirement**: Use `FlatVector::GetData<T>(output_vector)` (never `GetDataMutable<T>`), `FlatVector::Validity(output_vector)`, and C++11 loop syntax (no structured bindings or `if (init; cond)`).

## Edge Cases & Error Semantics

- **Trailing `0x00` payloads**: `HEXTORAW('010200')`, `HEXTORAW('00')`, and `HEXTORAW('DEADBEEF00')` must preserve exact byte lengths (`3`, `1`, `5`).
- **Truncation detection**: Keep `FP-OCI-02` truncation error reporting when `indicators[row] == -2 || indicators[row] > 0`.
- **Legacy transition safety**: Non-BLOB legacy `SetOracleOutputValue` callers stay protected from trailing-`'\0'` artifacts until `t06` switches `src/oracle_scan.cpp` atomically to `SQLT_CHR` + `PopulateOracleOutputColumn`.

## Public-Seam Test Blueprint

- Verify `make release && make lint && make test-unit` compiles cleanly under C++11 with DuckDB `v1.5.6` headers.
- Live `BLOB`/`RAW`/`LONG RAW` trailing-`0x00` and `DECIMAL` conversion assertions are added in `t11` and verified in `t15`.

## Verification

```bash
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] `PopulateOracleOutputColumn()` is implemented in `src/oracle_type_conversion.*` using DuckDB `v1.5.6` `FlatVector::GetData<T>` and direct `TryDecimalStringCast`.
- [ ] `LogicalTypeId::BLOB` never strips trailing `0x00` bytes in either `PopulateOracleOutputColumn` or `SetOracleOutputValue`.
- [ ] Zero `GetDataMutable` or C++17 constructs appear in `src/oracle_type_conversion.*`, and `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verified `TryDecimalStringCast` is exported in DuckDB `v1.5.6` (`duckdb/src/include/duckdb/common/operator/decimal_cast_operators.hpp`).
