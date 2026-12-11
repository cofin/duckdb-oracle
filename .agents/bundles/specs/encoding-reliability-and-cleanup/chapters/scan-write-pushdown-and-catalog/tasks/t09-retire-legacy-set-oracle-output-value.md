---
type: Task
id: "scan-write-pushdown-and-catalog:t09"
chapter_id: scan-write-pushdown-and-catalog
title: "Retire SetOracleOutputValue, temporary SQLT_STR shims, and header-public OracleConversionContext"
description: "Remove dead SetOracleOutputValue and temporary legacy SQLT_STR slicing helpers from oracle_type_conversion.cpp, move OracleConversionContext into the anonymous namespace, and switch metadata integer parsers to exact TrimmedSlice once t04 and t05 migrate to SQLT_CHR."
worksheet_format: compact
status: draft
state: completed
priority: P2
verification_strategy: characterization
depends_on:
  - "scan-write-pushdown-and-catalog:t04"
  - "scan-write-pushdown-and-catalog:t05"
read_set:
  - "src/include/oracle_type_conversion.hpp:1-31"
  - "src/oracle_type_conversion.cpp:1-90"
  - "src/oracle_type_conversion.cpp:220-307"
files:
  - src/include/oracle_type_conversion.hpp
  - src/oracle_type_conversion.cpp
tests: []
estimated_loc: 80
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
created_at: 2026-12-11T02:02:00Z
updated_at: 2026-12-11T02:02:00Z
commit: 015fc9f
sources:
  - id: type-conv-hdr
    resource: repo:src/include/oracle_type_conversion.hpp::SetOracleOutputValue
    title: "Oracle output conversion public header"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::SetOracleOutputValue
    title: "Legacy row-wise output conversion implementation"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleQueryFunction
    title: "Sole caller migrated to PopulateOracleOutputColumn in t04"
tags: [oracle, conversion, cleanup, dead-code]
completed_at: 2026-12-11T05:03:23Z
---

# Retire SetOracleOutputValue, temporary SQLT_STR shims, and header-public OracleConversionContext

## Objective & Scope Boundary

Eliminate the dead row-wise conversion path (~75 lines) and narrow the public header surface of `src/include/oracle_type_conversion.hpp` after `t04` migrates `OracleQueryFunction` (`src/oracle_scan.cpp:750`) to `SQLT_CHR` + `PopulateOracleOutputColumn` and `t05` migrates `OracleConnection::QueryWithStringBinds` (`src/oracle_connection.cpp:102`) to `SQLT_CHR`[^type-conv-hdr][^type-conv][^oracle-scan].

Out of scope: modifying `PopulateOracleOutputColumn` behavior, touching `src/oracle_scan.cpp` (owned by `t04` and `t10`), or updating OKF knowledge chapters (Chapter 3 `t07` updates `domains/oracle-oci.md` and `patterns/oci-batch-operations.md`).

## Bounded Read Manifest

- `"src/include/oracle_type_conversion.hpp:1-31"`
- `"src/oracle_type_conversion.cpp:1-90"`
- `"src/oracle_type_conversion.cpp:220-307"`

## Contracts & Edge Cases

- In `src/include/oracle_type_conversion.hpp`:
  - Remove `struct OracleConversionContext` and its doc comment (no cross-TU callers remain once `OracleQueryFunction` calls `PopulateOracleOutputColumn`).
  - Remove the `void SetOracleOutputValue(...)` declaration and its doc comment.
  - Keep `PopulateOracleOutputColumn`, `TryParseOracleMetadataInt`, `TryParseOracleMetadataIndex`, and `ParseOracleVectorElements` declared in `namespace duckdb`.
- In `src/oracle_type_conversion.cpp`:
  - Define `struct OracleConversionContext` inside the file-private anonymous `namespace { ... }` (used internally by `ConversionPrefix`, `ThrowConversionError`, `ParseBigInt`, `ParseFloat`, `ParseDouble`, `ParseTimestamp`, `ParseDecimalDirect`, and `ParseVectorJsonToList`), complying with `CPP-02` and `CPP-05`.
  - Delete `SetOracleOutputValue(...)` and the temporary `SQLT_STR` compatibility helpers (`LegacyStrSlice`, `LegacyTrimmedSlice`, `LegacyReadOracleString`), and verify `SetStringLikeValue`, `ParseDecimal`, and `TrimmedText` are absent.
  - Update `TryParseOracleMetadataInt` and `TryParseOracleMetadataIndex` to call `TrimmedSlice` directly (safe once `t05` switches `QueryWithStringBinds` to `SQLT_CHR`).
- Edge case: `TryParseOracleMetadataInt` and `TryParseOracleMetadataIndex` still guard empty inputs, whitespace padding, and negative values (for `TryParseOracleMetadataIndex`) identically.
- Edge case: `PopulateOracleOutputColumn` continues preserving trailing `0x00` bytes on `BLOB`/`RAW`/`LONG RAW` and exact `SQLT_CHR` byte lengths.

## Test Matrix

| Case | Check | Expected Outcome |
| --- | --- | --- |
| Zero dead conversion symbols | `grep -rn "SetOracleOutputValue\|SetStringLikeValue\|LegacyStrSlice\|LegacyTrimmedSlice\|LegacyReadOracleString" src/ test/` | Zero matches (exit `1` from `grep`) |
| No leaked conversion context in headers | `grep -rn "OracleConversionContext" src/include/` | Zero matches (exit `1` from `grep`) |
| Offline compile & static analysis | `make release && make lint` | Clean C++17 build with `clang-format` and `clang-tidy` exit `0` |
| Offline unit tests | `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |

## Verification

- Dead-symbol check: `test -z "$(grep -rn 'SetOracleOutputValue\|SetStringLikeValue\|LegacyStrSlice\|LegacyTrimmedSlice\|LegacyReadOracleString' src/ test/)" && test -z "$(grep -rn 'OracleConversionContext' src/include/)"`
- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_type_conversion.hpp src/oracle_type_conversion.cpp && make lint`
- Build and offline unit checks: `make release && make test-unit`

## Acceptance Criteria

- [ ] Maps to R8 and R11: `SetOracleOutputValue`, `SetStringLikeValue`, and temporary `Legacy*` helpers are removed from `src/include/oracle_type_conversion.hpp` and `src/oracle_type_conversion.cpp`.
- [ ] `OracleConversionContext` is confined to the anonymous namespace in `src/oracle_type_conversion.cpp` with zero references under `src/include/`.
- [ ] `TryParseOracleMetadataInt` and `TryParseOracleMetadataIndex` call `TrimmedSlice` directly.
- [ ] `make release && make lint && make test-unit` exits `0`.
