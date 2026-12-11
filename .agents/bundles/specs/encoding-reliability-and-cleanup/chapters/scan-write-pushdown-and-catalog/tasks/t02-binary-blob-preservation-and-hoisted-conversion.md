---
type: Task
id: "scan-write-pushdown-and-catalog:t02"
chapter_id: scan-write-pushdown-and-catalog
title: "Fix trailing-0x00 BLOB truncation, hoist column dispatch, and parse DECIMAL directly"
description: "Use exact (data, length) slicing in RawSlice for PopulateOracleOutputColumn and BLOB while keeping legacy SQLT_STR trailing-NUL stripping in SetOracleOutputValue until t04/t05/t09, hoist column dispatch, and parse DECIMAL directly via TryDecimalStringCast."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on: []
read_set:
  - "src/include/oracle_type_conversion.hpp:1-31"
  - "src/oracle_type_conversion.cpp:1-145"
  - "src/oracle_type_conversion.cpp:222-307"
  - "duckdb/src/include/duckdb/common/operator/decimal_cast_operators.hpp:679-730"
files:
  - src/include/oracle_type_conversion.hpp
  - src/oracle_type_conversion.cpp
tests: []
estimated_loc: 205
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
created_at: 2026-12-11T01:16:07Z
updated_at: 2026-12-11T02:02:00Z
commit: 015fc9f
sources:
  - id: type-conv-hdr
    resource: repo:src/include/oracle_type_conversion.hpp::SetOracleOutputValue
    title: "Oracle output conversion header"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::SetOracleOutputValue
    title: "OCI fetch slicing and DuckDB vector conversion"
  - id: decimal-cast
    resource: repo:duckdb/src/include/duckdb/common/operator/decimal_cast_operators.hpp::TryDecimalStringCast
    title: "DuckDB direct string-to-DECIMAL cast operator"
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
tags: [oracle, conversion, blob, decimal, performance]
completed_at: 2026-12-11T04:53:14Z
---

# Fix trailing-0x00 BLOB truncation, hoist column dispatch, and parse DECIMAL directly

## Objective & Scope Boundary

Fix silent trailing-`0x00` truncation on `BLOB`, `RAW`, and `LONG RAW` (`SQLT_BIN`) payloads by switching `RawSlice`, `TrimmedSlice`, and `ReadOracleString` to exact `(data, length)` slicing for `PopulateOracleOutputColumn` and `SetOracleOutputValue`'s `LogicalTypeId::BLOB` branch. Add `PopulateOracleOutputColumn` to hoist `target_type.id()` dispatch and `FlatVector::GetDataMutable` calls outside the per-row fetch loop, and parse `DECIMAL` values directly into flat `int16_t`/`int32_t`/`int64_t`/`hugeint_t` vectors via `TryDecimalStringCast` without per-row `std::string` or `Value` heap allocations[^type-conv-hdr][^type-conv][^decimal-cast][^research-audit].

Keep existing live `SQLT_STR` callers safe between Step 1 and Step 2: preserve trailing-`'\0'` stripping exclusively through temporary file-private `LegacyStrSlice` / `LegacyTrimmedSlice` / `LegacyReadOracleString` shims for non-BLOB branches of `SetOracleOutputValue` (while `src/oracle_scan.cpp:639` still defines `SQLT_STR`) and for `TryParseOracleMetadataInt` / `TryParseOracleMetadataIndex` (while `src/oracle_connection.cpp:102` still defines `SQLT_STR`).

Out of scope: switching `OracleQueryFunction` in `src/oracle_scan.cpp` to `SQLT_CHR` plus `PopulateOracleOutputColumn` (owned by `t04`), switching `OracleConnection::QueryWithStringBinds` to `SQLT_CHR` (owned by `t05`), and retiring `SetOracleOutputValue`, the temporary `Legacy*` shims, and header-public `OracleConversionContext` (owned by `t09`).

## Bounded Read Manifest

- `"src/include/oracle_type_conversion.hpp:1-31"`
- `"src/oracle_type_conversion.cpp:1-145"`
- `"src/oracle_type_conversion.cpp:222-307"`
- `"duckdb/src/include/duckdb/common/operator/decimal_cast_operators.hpp:679-730"`

## Symbol & Signature Contracts

1. In `src/include/oracle_type_conversion.hpp`:
   - Declare in `namespace duckdb`:
     ```cpp
     void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, idx_t row_count, const char *col_buf,
                                     ub4 element_size, const vector<sb2> &indicators, const vector<ub2> &return_lens,
                                     const LogicalType &target_type, const string &column_name,
                                     const string &oracle_type);
     ```
   - Temporarily retain `OracleConversionContext` and `SetOracleOutputValue` until `t04` migrates the sole caller (`src/oracle_scan.cpp:750`) and `t09` retires them; retain `TryParseOracleMetadataInt`, `TryParseOracleMetadataIndex`, and `ParseOracleVectorElements`.
2. In `src/oracle_type_conversion.cpp`:
   - Include `"oracle_type_conversion.hpp"` first, then `"duckdb/common/exception.hpp"`, `"duckdb/common/operator/cast_operators.hpp"`, `"duckdb/common/operator/decimal_cast_operators.hpp"`, `"duckdb/common/string_util.hpp"`, `"duckdb/common/types/decimal.hpp"`, `"duckdb/common/types/timestamp.hpp"`, and `<cmath>`.
   - Confine all file-private types and helpers (`OracleSlice`, `RawSlice`, `TrimmedSlice`, `ReadOracleString`, `LegacyStrSlice`, `LegacyTrimmedSlice`, `LegacyReadOracleString`, `ConversionPrefix`, `DisplayValue`, `ThrowConversionError`, `ParseBigInt`, `ParseFloat`, `ParseDouble`, `ParseTimestamp`, `ParseDecimalDirect`, `PopulateDecimalColumn`, `ParseVectorJsonToList`) inside an anonymous `namespace { ... }` per `cpp-code`, and remove unused `SetStringLikeValue`, `ParseDecimal`, and `TrimmedText`.
   - Fix `RawSlice(const char *data, ub2 length)` to return `{"", 0}` when `!data || length == 0`, and `{data, static_cast<size_t>(length)}` otherwise — never strip `data[length - 1] == '\0'`. Keep `TrimmedSlice` and `ReadOracleString` delegating to exact `RawSlice`.
   - Add temporary file-private `SQLT_STR` compatibility helpers (exclusively for legacy `SQLT_STR` callers until `t04` and `t05` switch to `SQLT_CHR` and `t09` deletes them):
     - `LegacyStrSlice(const char *data, ub2 length)`: return `{"", 0}` when `!data || length == 0`, else `{data, (data[length - 1] == '\0') ? static_cast<size_t>(length - 1) : static_cast<size_t>(length)}`.
     - `LegacyTrimmedSlice(const char *data, ub2 length)`: call `LegacyStrSlice(data, length)` and trim leading/trailing `StringUtil::CharacterIsSpace` characters.
     - `LegacyReadOracleString(const char *data, ub2 length)`: call `LegacyStrSlice(data, length)` and return `string(s.ptr, s.len)`.
   - Route `TryParseOracleMetadataInt` and `TryParseOracleMetadataIndex` through `LegacyTrimmedSlice` until `t05` switches `OracleConnection::QueryWithStringBinds` from `SQLT_STR` to `SQLT_CHR` (then `t09` switches them back to `TrimmedSlice` when deleting `Legacy*`).
   - Add templated `ParseDecimalDirect<T>(OracleSlice slice, uint8_t width, uint8_t scale, const OracleConversionContext &context)`:
     - Call `TryDecimalStringCast<T>(slice.ptr, slice.len, parsed, width, scale)` directly on `slice` without allocating `std::string` or `Value`.
     - On `slice.len == 0` or cast failure, call `ThrowConversionError(context, string(slice.ptr, slice.len), "expected DECIMAL literal")`.
   - Add templated `PopulateDecimalColumn<T>(Vector &output_vector, idx_t row_count, const char *col_buf, ub4 element_size, const vector<sb2> &indicators, const vector<ub2> &return_lens, const LogicalType &target_type, const string &column_name, const string &oracle_type)`:
     - Extract `width = DecimalType::GetWidth(target_type)`, `scale = DecimalType::GetScale(target_type)`, and `auto *target_data = FlatVector::GetDataMutable<T>(output_vector);` once before the loop.
     - For `row_idx = 0..row_count`: if `indicators[row_idx] == -1`, call `FlatVector::SetNull(output_vector, row_idx, true)`; else compute `const char *ptr = col_buf + (static_cast<size_t>(row_idx) * static_cast<size_t>(element_size));`, take `TrimmedSlice(ptr, return_lens[row_idx])`, and store `ParseDecimalDirect<T>(...)` directly into `target_data[row_idx]`. Construct `OracleConversionContext` only on the error branch.
   - Implement `PopulateOracleOutputColumn(...)` using exact `RawSlice`, `TrimmedSlice`, and `ReadOracleString` throughout (never stripping `'\0'`):
     - Return early if `row_count == 0`.
     - Switch once on `target_type.id()` outside the row loop:
       - `LogicalTypeId::VARCHAR`: acquire `FlatVector::GetDataMutable<string_t>(output_vector)` once; per row write `StringVector::AddString(output_vector, s.ptr, s.len)` using `RawSlice` or `FlatVector::SetNull`.
       - `LogicalTypeId::BLOB`: acquire `FlatVector::GetDataMutable<string_t>(output_vector)` once; per row write `StringVector::AddStringOrBlob(output_vector, string_t(s.ptr, static_cast<uint32_t>(s.len)))` using `RawSlice` or `FlatVector::SetNull`.
       - `LogicalTypeId::BIGINT`, `LogicalTypeId::FLOAT`, `LogicalTypeId::DOUBLE`, `LogicalTypeId::TIMESTAMP`, `LogicalTypeId::TIMESTAMP_TZ`: acquire `FlatVector::GetDataMutable<T>` once and run tight per-row loop calling `ParseBigInt`/`ParseFloat`/`ParseDouble`/`ParseTimestamp` on `TrimmedSlice`.
       - `LogicalTypeId::DECIMAL`: switch once on `target_type.InternalType()` (`PhysicalType::INT16` -> `int16_t`, `PhysicalType::INT32` -> `int32_t`, `PhysicalType::INT64` -> `int64_t`, `PhysicalType::INT128` -> `hugeint_t`, default -> `throw InternalException("unsupported DECIMAL physical type")`) calling `PopulateDecimalColumn<T>`.
       - `LogicalTypeId::LIST`: per row check null, else `ReadOracleString` + `output_vector.SetValue(row_idx, ParseVectorJsonToList(...))`.
       - `LogicalTypeId::GEOMETRY`: per row check null, else `ReadOracleString` + `Value(value).CastAs(context, target_type)` preserving existing spatial error wording.
       - `default`: per row check null, else `ReadOracleString` + `Value(value).DefaultCastAs(target_type)` preserving existing error wording.
   - Update transitional `SetOracleOutputValue` (retired in `t09`):
     - `LogicalTypeId::BLOB`: use exact `RawSlice(data, length)` and write `StringVector::AddStringOrBlob(output_vector, string_t(s.ptr, static_cast<uint32_t>(s.len)))` directly into `FlatVector::GetDataMutable<string_t>(output_vector)[row_index]` so `SQLT_BIN` preserves trailing `0x00` immediately.
     - `LogicalTypeId::VARCHAR`: use `LegacyStrSlice(data, length)` and write `StringVector::AddString(output_vector, s.ptr, s.len)` into `FlatVector::GetDataMutable<string_t>(output_vector)[row_index]`.
     - `LogicalTypeId::BIGINT`, `FLOAT`, `DOUBLE`, `TIMESTAMP`, `TIMESTAMP_TZ`: use `LegacyTrimmedSlice(data, length)`.
     - `LogicalTypeId::DECIMAL`: use `LegacyTrimmedSlice(data, length)` and dispatch `target_type.InternalType()` via `ParseDecimalDirect<T>` into `FlatVector::GetDataMutable<T>`.
     - `LogicalTypeId::LIST`, `GEOMETRY`, `default`: use `LegacyReadOracleString(data, length)`.

## Edge Cases & Error Semantics

- `BLOB` / `RAW` / `LONG RAW` values ending in `0x00` (such as `\x01\x02\x00` or single-byte `\x00`) preserve exact byte count `length` in both `PopulateOracleOutputColumn` and `SetOracleOutputValue`'s `LogicalTypeId::BLOB` branch.
- Intermediate commit safety between Step 1 (`t02`) and Step 2 (`t04` / `t05`): while `src/oracle_scan.cpp:639` and `src/oracle_connection.cpp:102` still define non-BLOB columns using `SQLT_STR` (where OCI includes the trailing NUL byte in `return_lens`), `LegacyStrSlice`, `LegacyTrimmedSlice`, and `LegacyReadOracleString` strip the trailing `'\0'` exclusively for non-BLOB `SetOracleOutputValue` branches and `TryParseOracleMetadataInt` / `TryParseOracleMetadataIndex`. Numeric, temporal, `DECIMAL`, and `VARCHAR` scans remain live-Oracle-safe on every commit until `t04` atomically switches `src/oracle_scan.cpp` to `SQLT_CHR` + `PopulateOracleOutputColumn` and `t05` switches `src/oracle_connection.cpp` to `SQLT_CHR`.
- Empty binary or text values (`length == 0`) return `""` with length `0` without dereferencing `data[-1]`.
- Oracle decimal text formats without a leading zero (`".5"`, `"-.5"`), with scientific notation (`"1E-5"`), or up to 38 digits (`PhysicalType::INT128` `hugeint_t`) parse directly via `TryDecimalStringCast`. Overflow or non-numeric literals throw `InvalidInputException` with column, Oracle type, DuckDB type, and row index context.
- Stride offset arithmetic uses `static_cast<size_t>(row_idx) * static_cast<size_t>(element_size)` so wide `65535`-byte buffers at `array_size = 2048` never overflow 32-bit `ub4`.
- `PopulateOracleOutputColumn` does not call `SetCardinalityUnsafe`; callers continue calling `output.SetChildCardinality(rows_fetched)`.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline unit surface | `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |
| Trailing-`0x00` binary preservation | `BLOB`/`RAW` ending in `0x00` | Exact byte length and trailing `0x00` preserved (verified live in Chapter 3) |
| Direct `DECIMAL` widths | `DECIMAL(4,2)` (`INT16`), `DECIMAL(9,2)` (`INT32`), `DECIMAL(18,4)` (`INT64`), `DECIMAL(38,10)` (`INT128`) | Exact numeric values populated into flat vectors; malformed input throws `InvalidInputException` |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_type_conversion.hpp src/oracle_type_conversion.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] Maps to R8: `RawSlice` preserves trailing `0x00` bytes across `PopulateOracleOutputColumn` and `SetOracleOutputValue`'s `LogicalTypeId::BLOB` branch, while temporary `Legacy*` helpers keep legacy non-BLOB `SQLT_STR` paths in `SetOracleOutputValue` and metadata parsers NUL-safe until `t04`/`t05`/`t09`.
- [ ] `PopulateOracleOutputColumn` hoists `target_type.id()` and `FlatVector::GetDataMutable` outside the row loop, and unused `SetStringLikeValue`, `ParseDecimal`, and `TrimmedText` helpers are removed.
- [ ] `DECIMAL` columns parse directly into `int16_t`/`int32_t`/`int64_t`/`hugeint_t` flat vectors via `TryDecimalStringCast` with zero per-row `std::string` or `Value` allocations on the happy path.
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Implemented `PopulateOracleOutputColumn` in `src/include/oracle_type_conversion.hpp` and `src/oracle_type_conversion.cpp` with exact `(data, length)` slicing (`RawSlice`, `TrimmedSlice`, `ReadOracleString`), hoisted `target_type.id()` dispatch and `FlatVector::GetDataMutable<T>` acquisition, and direct `DECIMAL` parsing via `TryDecimalStringCast<T>` (`int16_t`, `int32_t`, `int64_t`, `hugeint_t`).
- Preserved intermediate live-Oracle `SQLT_STR` compatibility via file-private `LegacyStrSlice` / `LegacyTrimmedSlice` / `LegacyReadOracleString` for non-BLOB branches of `SetOracleOutputValue` and `TryParseOracleMetadataInt` / `TryParseOracleMetadataIndex` until `t04`, `t05`, and `t09`.
- Caveats / unverified paths:
  - Live Oracle verification of trailing-`0x00` `BLOB`/`RAW`/`LONG RAW` payloads and direct `DECIMAL` widths is deferred to Chapter 3 (`make integration` with Oracle 23ai container).
  - In the offline sandbox environment, `make release` required `CCACHE_DISABLE=1` (read-only `~/.cache/ccache`), and `make lint` (`format-check`) failed trying to pip-install `black==24.*`; verified equivalent `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && CCACHE_DISABLE=1 make tidy-check` (all 16 files clean), `CCACHE_DISABLE=1 make release`, and `make test-unit` (17/17 passed).
