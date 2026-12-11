---
type: Task
id: "zero-rtt-pool-catalog-and-binary-scans:t07"
chapter_id: zero-rtt-pool-catalog-and-binary-scans
title: "Implement pure-C++ SQLT_NUM, SQLT_DAT, OCIDateTime, OR-reduction memcpy, and direct ListVector::Reserve VECTOR column decoders"
description: "Extend PopulateOracleOutputColumn with an OracleColumnBatch overload decoding native SQLT_INT/SQLT_BFLOAT/SQLT_BDOUBLE via branchless all-valid memcpy, 7-byte SQLT_DAT, 21-byte pure-C++ base-100 SQLT_NUM into int16_t/int32_t/int64_t/hugeint_t, OCIDateTime* arrays for TIMESTAMP/TZ/LTZ, and direct ListVector::Reserve VECTOR decoding with zero Value boxing."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: behavior_tdd
depends_on:
  - "zero-rtt-pool-catalog-and-binary-scans:t01"
read_set:
  - "src/include/oracle_type_conversion.hpp:1-31"
  - "src/oracle_type_conversion.cpp:1-145"
  - "src/oracle_type_conversion.cpp:142-250"
  - "duckdb/src/include/duckdb/common/vector/list_vector.hpp:77-115"
  - "duckdb/src/include/duckdb/common/types/date.hpp:155-170"
  - "duckdb/src/include/duckdb/common/types/time.hpp:38-58"
  - "duckdb/src/include/duckdb/common/types/timestamp.hpp:85-100"
  - "duckdb/src/include/duckdb/common/types/hugeint.hpp:165-175"
files:
  - src/include/oracle_type_conversion.hpp
  - src/oracle_type_conversion.cpp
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
created_at: 2026-12-11T01:56:26Z
commit: d90772d
tags: [oracle, conversion, binary-defines, decimal, timestamp, vector]
sources:
  - id: type-conv-hdr
    resource: repo:src/include/oracle_type_conversion.hpp
    title: "Oracle output conversion header"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp
    title: "OCI buffer decoding and DuckDB vector population"
  - id: adr-002
    resource: repo:.agents/bundles/knowledge/decisions/adr-002-oracle-number-mapping.md
    title: "ADR-002: Configurable unconstrained NUMBER mapping and decimal text write binding"
  - id: sibling-spec
    resource: repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md
    title: "Prerequisite specification establishing RawSlice BLOB preservation and base PopulateOracleOutputColumn"
completed_at: 2026-12-11T16:33:54Z
---

# Implement pure-C++ SQLT_NUM, SQLT_DAT, OCIDateTime, OR-reduction memcpy, and direct ListVector::Reserve VECTOR column decoders

## Objective & Scope Boundary

Upgrade `src/include/oracle_type_conversion.hpp` and `src/oracle_type_conversion.cpp` to decode native OCI binary buffers directly into DuckDB flat and list vectors: single-`std::memcpy` all-valid copies for `SQLT_INT` (`BIGINT`), `SQLT_BFLOAT` (`FLOAT`), and `SQLT_BDOUBLE` (`DOUBLE`); 7-byte `SQLT_DAT` decoding; 21-byte pure-C++ base-100 `SQLT_NUM` decoding directly into `int16_t`/`int32_t`/`int64_t`/`hugeint_t`; `OCIDateTime*` array decoding for `SQLT_TIMESTAMP`/`SQLT_TIMESTAMP_TZ`/`SQLT_TIMESTAMP_LTZ` via `ctx->authp`; and direct `ListVector::Reserve` + `ListVector::GetChildMutable` population for Oracle `VECTOR` with zero `Value` boxing[^type-conv-hdr][^type-conv][^adr-002].

Out of scope:
- Do not remove `RawSlice`'s trailing-`0x00` `BLOB` fix or `TryDecimalStringCast` text fallback (still used when `define_type == SQLT_CHR`)[^sibling-spec]. Note that `encoding-reliability-and-cleanup` (`t09`) already retired `SetOracleOutputValue` and moved `OracleConversionContext` into `src/oracle_type_conversion.cpp`'s anonymous namespace.
- Do not modify `src/oracle_scan.cpp` or `src/include/oracle_table_function.hpp` (owned by `t09`; keep the 10-argument `PopulateOracleOutputColumn` overload forwarding to the new `OracleColumnBatch` overload so `t07` builds independently).

## Bounded Read Manifest

- `"src/include/oracle_type_conversion.hpp:1-31"` — `PopulateOracleOutputColumn` and metadata/vector helper declarations.
- `"src/oracle_type_conversion.cpp:1-145"` — `RawSlice`, `TrimmedSlice`, `ParseBigInt`/`ParseFloat`/`ParseDouble`/`ParseTimestamp`, and `PopulateDecimalColumn`.
- `"src/oracle_type_conversion.cpp:142-250"` — `ParseOracleVectorElements` and `ParseVectorJsonToList`.
- `"duckdb/src/include/duckdb/common/vector/list_vector.hpp:77-115"` — non-deprecated `ListVector::GetChildMutable`, `Reserve`, `GetListSize`, `GetListCapacity`, `SetListSize`.
- `"duckdb/src/include/duckdb/common/types/date.hpp:155-170"` — `Date::TryFromDate`.
- `"duckdb/src/include/duckdb/common/types/time.hpp:38-58"` — `Time::FromTime` and `Time::IsValidTime`.
- `"duckdb/src/include/duckdb/common/types/timestamp.hpp:85-100"` — `Timestamp::TryFromDatetime`.
- `"duckdb/src/include/duckdb/common/types/hugeint.hpp:165-175"` — `Hugeint::POWERS_OF_TEN`.

## Symbol & Signature Contracts

1. **`src/include/oracle_type_conversion.hpp`**:
   - Define `OracleColumnBatch`:
     ```cpp
     struct OracleColumnBatch {
         idx_t row_count = 0;
         ub2 define_type = SQLT_CHR;
         const char *data = nullptr;
         ub4 element_size = 0;
         const OCIDateTime *const *datetime_ptrs = nullptr;
         OCISession *session = nullptr;
         OCIError *errhp = nullptr;
         const sb2 *indicators = nullptr;
         const ub2 *return_lens = nullptr;
         bool all_valid = false;
         const LogicalType &target_type;
         const string &column_name;
         const string &oracle_type;
     };
     ```
   - Declare:
     ```cpp
     void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, const OracleColumnBatch &batch);
     ```
   - Keep the existing 10-argument `PopulateOracleOutputColumn` declaration (forwarding to the `OracleColumnBatch` overload with `define_type = target_type.id() == LogicalTypeId::BLOB ? SQLT_BIN : SQLT_CHR` and computing `all_valid` via OR-reduction) alongside `TryParseOracleMetadataInt`, `TryParseOracleMetadataIndex`, and `ParseOracleVectorElements` (keeping `OracleConversionContext` private inside `src/oracle_type_conversion.cpp`'s anonymous namespace).
2. **`src/oracle_type_conversion.cpp`**:
   - Include `"oracle_type_conversion.hpp"` first, then `"oracle_utils.hpp"`, `"duckdb/common/exception.hpp"`, `"duckdb/common/operator/cast_operators.hpp"`, `"duckdb/common/operator/decimal_cast_operators.hpp"`, `"duckdb/common/operator/subtract.hpp"`, `"duckdb/common/string_util.hpp"`, `"duckdb/common/types/date.hpp"`, `"duckdb/common/types/decimal.hpp"`, `"duckdb/common/types/hugeint.hpp"`, `"duckdb/common/types/interval.hpp"`, `"duckdb/common/types/time.hpp"`, `"duckdb/common/types/timestamp.hpp"`, `"duckdb/common/types/uhugeint.hpp"`, `"duckdb/common/vector/list_vector.hpp"`, `<cmath>`, and `<cstring>`.
   - Confine all internal decoders inside `namespace { ... }` per `cpp-code`:
     - **Branchless OR-reduction helper**:
       ```cpp
       bool IndicatorsAllValid(const sb2 *indicators, idx_t row_count) noexcept {
           sb2 mask = 0;
           for (idx_t r = 0; r < row_count; r++) {
               mask |= indicators[r];
           }
           return mask == 0;
       }
       ```
     - **Binary fixed-width scalar helper `PopulateBinaryScalarColumn<T>(Vector &output_vector, const OracleColumnBatch &batch)`** (for `SQLT_INT` -> `int64_t`, `SQLT_BFLOAT` -> `float`, `SQLT_BDOUBLE` -> `double`):
       - Acquire `auto *target_data = FlatVector::GetDataMutable<T>(output_vector);`.
       - When `batch.all_valid`: execute a single `std::memcpy(target_data, batch.data, static_cast<size_t>(batch.row_count) * sizeof(T));` and return.
       - Otherwise loop `0..batch.row_count`: if `batch.indicators[r] == -1`, call `FlatVector::SetNull(output_vector, r, true)`; else `std::memcpy(&target_data[r], batch.data + (static_cast<size_t>(r) * sizeof(T)), sizeof(T));`.
     - **7-byte Oracle `SQLT_DAT` decoder `DecodeOracleBinaryDate(const uint8_t *bytes, ub2 len, const OracleConversionContext &context)`**:
       - Require `len == 7`.
       - Decode `int32_t year = (static_cast<int32_t>(bytes[0]) - 100) * 100 + (static_cast<int32_t>(bytes[1]) - 100);`, `int32_t month = bytes[2];`, `int32_t day = bytes[3];`, `int32_t hour = static_cast<int32_t>(bytes[4]) - 1;`, `int32_t minute = static_cast<int32_t>(bytes[5]) - 1;`, `int32_t second = static_cast<int32_t>(bytes[6]) - 1;`.
       - Validate `Date::TryFromDate(year, month, day, date)`, `Time::IsValidTime(hour, minute, second, 0)`, and `Timestamp::TryFromDatetime(date, Time::FromTime(hour, minute, second, 0), ts)` with `ts.IsFinite()`, else `ThrowConversionError(context, "<SQLT_DAT>", "invalid Oracle binary DATE")`.
     - **`OCIDateTime*` decoder `DecodeOracleDateTime(const OCIDateTime *dt, ub2 define_type, OCISession *session, OCIError *errhp, const OracleConversionContext &context)`**:
       - Call `OCIDateTimeGetDate(session, errhp, dt, &year, &month, &day)` and `OCIDateTimeGetTime(session, errhp, dt, &hour, &min, &sec, &fsec)` checking `OCI_SUCCESS` (throwing via `CheckOCIError` on OCI failure).
       - Compute `int32_t micros = static_cast<int32_t>(fsec / 1000);`.
       - Validate `Date::TryFromDate(year, month, day, date)`, `Time::IsValidTime(hour, min, sec, micros)`, and `Timestamp::TryFromDatetime(date, Time::FromTime(hour, min, sec, micros), ts)` with `ts.IsFinite()`.
       - If `define_type == SQLT_TIMESTAMP_TZ`: call `CheckOCIError(OCIDateTimeGetTimeZoneOffset(session, errhp, dt, &tz_hour, &tz_min), errhp, "Failed to get OCI datetime timezone offset")` (`sb1 tz_hour = 0, tz_min = 0;`), compute `const int64_t delta = (static_cast<int64_t>(tz_hour) * Interval::MICROS_PER_HOUR) + (static_cast<int64_t>(tz_min) * Interval::MICROS_PER_MINUTE);`, and subtract with overflow check via `TrySubtractOperator::Operation(ts.value, delta, ts.value)` + `ts.IsFinite()`, else `ThrowConversionError(context, "<OCIDateTime>", "TIMESTAMP WITH TIME ZONE out of DuckDB range")`.
       - For `SQLT_TIMESTAMP` and `SQLT_TIMESTAMP_LTZ`, do not subtract a timezone offset (`session` carries `TIME_ZONE = '+00:00'`, so `OCIDateTimeGetDate`/`GetTime` already returns UTC for `SQLT_TIMESTAMP_LTZ`).
     - **Pure-C++ 21-byte `SQLT_NUM` decoder `DecodeOracleBinaryNumber<T>(const uint8_t *bytes, ub2 len, uint8_t width, uint8_t scale, const OracleConversionContext &context)`**:
       - Reject `len == 0 || len > 21` via `ThrowConversionError`.
       - Zero check: `if (len == 1 && bytes[0] == 0x80) { return static_cast<T>(0); }`.
       - Reject Oracle internal `-Inf` (`len == 1 && bytes[0] == 0x00`) and `+Inf` (`len == 2 && bytes[0] == 0xFF && bytes[1] == 0x65`).
       - Determine sign and exponent:
         - Positive (`(bytes[0] & 0x80) != 0`): `is_negative = false; exp100 = static_cast<int32_t>(bytes[0] & 0x7F) - 65; end_idx = len;`.
         - Negative (`(bytes[0] & 0x80) == 0`): `is_negative = true; exp100 = static_cast<int32_t>((~bytes[0]) & 0x7F) - 65; end_idx = (len > 1 && bytes[len - 1] == 0x66) ? (len - 1) : len;` (never strip byte 20 on 21-byte negative numbers that omit `0x66`).
       - If `end_idx <= 1` (empty mantissa / negative zero): return `static_cast<T>(0)`.
       - Decode `k = end_idx - 1` base-100 bytes into stack array `uint8_t dec[40]` (`2 * k` decimal digits):
         - Positive byte `b`: require `b >= 1 && b <= 100`, `d = b - 1`.
         - Negative byte `b`: require `b >= 2 && b <= 101`, `d = 101 - b`.
         - Write `dec[2 * i] = d / 10; dec[2 * i + 1] = d % 10;`.
       - Strip leading zero digits (`start`); if `start == 2 * k`, return `static_cast<T>(0)` (handles negative zero).
       - Let `int32_t n = static_cast<int32_t>(2 * k - start);`, `int32_t decimal_exp = 2 * (exp100 - static_cast<int32_t>(k - 1));`, and `int32_t shift = decimal_exp + static_cast<int32_t>(scale);`.
       - Compute scaled magnitude in `uhugeint_t mag = 0;` and `const uhugeint_t limit(Hugeint::POWERS_OF_TEN[width].upper, Hugeint::POWERS_OF_TEN[width].lower);`:
         - If `shift < 0`:
           - `int32_t drop = -shift;`
           - If `drop > n`: return `static_cast<T>(0)`.
           - `int32_t keep = n - drop;`
           - If `keep > static_cast<int32_t>(width)`: `ThrowConversionError(context, "<SQLT_NUM>", "DECIMAL value exceeds target precision")`.
           - Accumulate `for (int32_t i = 0; i < keep; i++) { mag = mag * 10 + dec[start + i]; }`.
           - Half-away-from-zero rounding matching `TryDecimalStringCast`: if `dec[start + keep] >= 5`, `mag += 1;`.
         - Else (`shift >= 0`):
           - If `n + shift > static_cast<int32_t>(width)`: `ThrowConversionError(context, "<SQLT_NUM>", "DECIMAL value exceeds target precision")`.
           - Accumulate `for (int32_t i = 0; i < n; i++) { mag = mag * 10 + dec[start + i]; }`.
           - If `shift > 0`: multiply `mag *= uhugeint_t(Hugeint::POWERS_OF_TEN[shift].upper, Hugeint::POWERS_OF_TEN[shift].lower);`.
       - Final range check: if `mag >= limit`, `ThrowConversionError(context, "<SQLT_NUM>", "DECIMAL value exceeds target precision")`.
       - Return signed `T`: if `mag == 0`, return `static_cast<T>(0)`; for `hugeint_t`, `hugeint_t signed_val(static_cast<int64_t>(mag.upper), mag.lower); return is_negative ? -signed_val : signed_val;`; for `int16_t`/`int32_t`/`int64_t`, `auto signed_val = static_cast<T>(mag.lower); return is_negative ? static_cast<T>(-signed_val) : signed_val;`.
     - **Direct `ListVector::Reserve` `VECTOR` column populator `PopulateVectorListColumn<ElemT>(Vector &output_vector, const OracleColumnBatch &batch)`** (`ElemT` is `float` or `double`):
       - Acquire `auto *list_entries = FlatVector::GetDataMutable<list_entry_t>(output_vector);`.
       - Track `idx_t current_offset = ListVector::GetListSize(output_vector);` and `idx_t capacity = ListVector::GetListCapacity(output_vector);`.
       - Reuse one `vector<ElemT> row_values;` declared ONCE outside the row loop (zero per-row heap allocations and zero `Value` boxing).
       - For each row `row_idx = 0..batch.row_count`:
         - If `!batch.all_valid && batch.indicators[row_idx] == -1`: `FlatVector::SetNull(output_vector, row_idx, true); list_entries[row_idx] = list_entry_t {current_offset, 0}; continue;`.
         - Parse `"[v1, v2, ...]"` directly from `RawSlice(ptr, batch.return_lens[row_idx])` into `row_values` (preserving exact whitespace, finite, float-range, and empty-element checks from `ParseOracleVectorElements`, throwing `ThrowConversionError` on failure).
         - Grow capacity if `current_offset + row_values.size() > capacity`: `capacity = MaxValue<idx_t>(current_offset + row_values.size(), MaxValue<idx_t>(capacity * 2, 64)); ListVector::Reserve(output_vector, capacity);`.
         - Fetch `auto *child_data = FlatVector::GetDataMutable<ElemT>(ListVector::GetChildMutable(output_vector));` AFTER `ListVector::Reserve` and copy via `std::memcpy(child_data + current_offset, row_values.data(), row_values.size() * sizeof(ElemT))` when `!row_values.empty()`.
         - Write `list_entries[row_idx] = list_entry_t {current_offset, row_values.size()};` and advance `current_offset += row_values.size();`.
       - Finish with `ListVector::SetListSize(output_vector, current_offset);`.
   - Implement `PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, const OracleColumnBatch &batch)`:
     - Return early if `batch.row_count == 0`.
     - Dispatch once on `batch.target_type.id()` and `batch.define_type`:
       - `LogicalTypeId::BIGINT`: `SQLT_INT` -> `PopulateBinaryScalarColumn<int64_t>`; else existing text `ParseBigInt` loop (respecting `batch.all_valid`).
       - `LogicalTypeId::FLOAT`: `SQLT_BFLOAT` -> `PopulateBinaryScalarColumn<float>`; else existing text `ParseFloat` loop.
       - `LogicalTypeId::DOUBLE`: `SQLT_BDOUBLE` -> `PopulateBinaryScalarColumn<double>`; else existing text `ParseDouble` loop.
       - `LogicalTypeId::DECIMAL`: `SQLT_NUM` -> switch once on `batch.target_type.InternalType()` (`INT16`/`INT32`/`INT64`/`INT128`) calling `PopulateBinaryDecimalColumn<T>`; else existing `PopulateDecimalColumn<T>` (`TryDecimalStringCast`).
       - `LogicalTypeId::TIMESTAMP` / `LogicalTypeId::TIMESTAMP_TZ`: `SQLT_DAT` -> tight `DecodeOracleBinaryDate` loop; `SQLT_TIMESTAMP`/`SQLT_TIMESTAMP_TZ`/`SQLT_TIMESTAMP_LTZ` -> tight `DecodeOracleDateTime` loop; else existing `ParseTimestamp` text loop.
       - `LogicalTypeId::LIST`: dispatch `ListType::GetChildType(batch.target_type).id() == LogicalTypeId::DOUBLE` -> `PopulateVectorListColumn<double>`, else `PopulateVectorListColumn<float>`. Delete the now-unused `ParseVectorJsonToList` helper to keep `-Werror` / `clang-tidy` free of unused-function diagnostics.
       - `LogicalTypeId::VARCHAR`, `LogicalTypeId::BLOB`, `LogicalTypeId::GEOMETRY`, `default`: preserve exact existing hoisted loops (using `batch.all_valid` to skip per-row null checks when true).

## Edge Cases & Error Semantics

- **21-byte negative `SQLT_NUM`**: Oracle omits the trailing `0x66` byte when all 20 mantissa bytes are used; checking `bytes[len - 1] == 0x66` handles both `< 21`-byte and `21`-byte negative values cleanly.
- **Negative zero & fractional rounding**: `[0x3E, 0x66]` or all-zero mantissa returns `0`; rounding `9.99` to `DECIMAL(2, 1)` triggers `mag == 100 >= limit` and throws `InvalidInputException` matching `TryDecimalStringCast`.
- **Negative scale & `scale > precision`**: `NUMBER(10, -2)` (`DECIMAL(12, 0)`) shifts left cleanly (`shift = decimal_exp + 0 > 0`), and `NUMBER(2, 5)` (`DECIMAL(5, 5)`) shifts cleanly without intermediate overflow.
- **Pre-1970 dates/timestamps & microseconds**: `Date::TryFromDate` and `Timestamp::TryFromDatetime` handle negative epoch offsets (for example `1900-01-01`, `1969-12-31 23:59:59.999999`) accurately; `fsec / 1000` matches DuckDB microsecond precision.
- **`ListVector::Reserve` invalidation**: Always obtain `FlatVector::GetDataMutable<ElemT>(ListVector::GetChildMutable(output_vector))` after `ListVector::Reserve` so buffer reallocation never leaves a dangling child pointer.
- **Cardinality invariant**: `PopulateOracleOutputColumn` never calls `SetCardinalityUnsafe`; callers continue calling `output.SetChildCardinality(rows_fetched)`.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline unit surface | `make test-unit` | All unit tests pass without Instant Client installed |
| Binary decode fidelity | `SQLT_INT`/`BFLOAT`/`BDOUBLE`/`DAT`/`NUM`/`OCIDateTime` + `VECTOR` across `test/integration_tests/oracle/type_conversion.test` (wired in `t09` and verified live at chapter checkpoint + Chapter 3) | Bit-exact numeric, decimal, temporal, timezone, and vector outputs with zero `Value` boxing |

## Verification

```bash
clang-format --dry-run --Werror src/include/oracle_type_conversion.hpp src/oracle_type_conversion.cpp
make release
make lint
make test-unit
```

## Acceptance Criteria

- [ ] Maps to R5: `OracleColumnBatch` and `PopulateOracleOutputColumn(..., const OracleColumnBatch &)` decode `SQLT_INT`/`SQLT_BFLOAT`/`SQLT_BDOUBLE` (single-`std::memcpy` when `all_valid`), 7-byte `SQLT_DAT`, 21-byte pure-C++ `SQLT_NUM` (all four physical `DECIMAL` widths), `OCIDateTime*` (`TIMESTAMP`/`TZ`/`LTZ` via `ctx->authp`), and direct `ListVector::Reserve` `VECTOR` lists.
- [ ] `SQLT_NUM` handles zero, negative zero, 21-byte negative numbers without `0x66`, negative scale, `scale > precision`, 38-digit `hugeint_t`, half-away-from-zero rounding, and overflow rejection.
- [ ] Direct `VECTOR` decoding uses only non-deprecated DuckDB `v2.0.1` `ListVector` APIs (`FlatVector::GetDataMutable<list_entry_t>`, `ListVector::Reserve`, `ListVector::GetChildMutable`, `ListVector::SetListSize`) with zero `Value` boxing, and dead `ParseVectorJsonToList` is deleted.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- In DuckDB `v2.0.1`, `ListVector::GetData` and `ListVector::GetEntry` are marked `[[deprecated]]`; using `FlatVector::GetDataMutable<list_entry_t>` and `ListVector::GetChildMutable` keeps `clang-tidy` and builds warning-free.
- Offline sandbox verification: `CCACHE_DISABLE=1 make release`, `make test-unit` (17/17 passed), `clang-format --dry-run --Werror src/include/oracle_type_conversion.hpp src/oracle_type_conversion.cpp`, and `clang-tidy` via `build/tidy` on `src/oracle_type_conversion.cpp` (with full `src/` header filter) all exited `0`. `make lint`'s `format-check` target could not install `black==24.*` offline in the sandbox, and live `OCIDateTime*` / container Oracle 23ai integration tests remain deferred to `t09` wiring and the chapter checkpoint.
