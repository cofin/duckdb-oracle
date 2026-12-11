---
type: Task
id: "backport-and-release-v156:t08"
chapter_id: backport-and-release-v156
title: "Backport write SQLCS_NCHAR, Timestamp::IsFinite guard, duckdb_fmt formatting, and NVARCHAR2 pushdown to v1.5.6"
description: "Propagate charset_forms and SQLCS_NCHAR write binds, guard non-finite SQLT_ODT timestamps with Timestamp::IsFinite, lower initial write buffer floor to 64B, switch FormatOracleVector to duckdb_fmt::memory_buffer, migrate write statements to PrepareOCIStatement, emit N'...' NVARCHAR2 pushdown literals with v1.5.6 expression APIs, and replace remaining ORACLE_DEBUG calls."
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
  - "src/include/oracle_write.hpp:1-90"
  - "src/storage/oracle_write.cpp:30-749"
  - "src/oracle_pushdown.cpp:1-528"
files:
  - src/include/oracle_write.hpp
  - src/storage/oracle_write.cpp
  - src/oracle_pushdown.cpp
tests: []
estimated_loc: 200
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
tags: [backport, cpp11, write, pushdown, nchar, performance]
sources:
  - id: oracle-write-hdr
    resource: "repo:src/include/oracle_write.hpp::OracleWriteGlobalState"
    title: "Batched INSERT bind data and write state header"
  - id: oracle-write
    resource: "repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink"
    title: "Batched INSERT array bind and vector formatting"
  - id: pushdown
    resource: "repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter"
    title: "Complex filter pushdown SQL generation"
  - id: encoding-spec
    resource: "repo:.agents/bundles/specs/encoding-reliability-and-cleanup/spec.md"
    title: "Main branch write and pushdown NCHAR contracts"
---

# Backport write SQLCS_NCHAR, Timestamp::IsFinite guard, duckdb_fmt formatting, and NVARCHAR2 pushdown to v1.5.6

## Objective & Scope Boundary

Complete the C++11 / DuckDB `v1.5.6` backport across the write pipeline (`src/include/oracle_write.hpp`, `src/storage/oracle_write.cpp`) and filter pushdown (`src/oracle_pushdown.cpp`)[^oracle-write-hdr][^oracle-write][^pushdown][^encoding-spec].

Out of scope for this task:
- Do not modify `src/oracle_scan.cpp` (`t06`) or retire legacy OCI helpers yet (`t09`).

## Bounded Read Manifest

- `src/include/oracle_write.hpp:1-90`
- `src/storage/oracle_write.cpp:30-749`
- `src/oracle_pushdown.cpp:1-528`

## Symbol & Signature Contracts

1. **`src/include/oracle_write.hpp`**:
   - Add `vector<ub1> charset_forms;` to `OracleWriteBindData`.
   - Switch `OracleWriteGlobalState::stmthp` to `OCIStmtPtr` (managed by `PrepareOCIStatement` / `OCIStmtReleaseDeleter`) declared AFTER `connection`, add `idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS` to `OracleWriteGlobalState`'s constructor, and pass `const vector<ub1> &charset_forms` into `OracleWriteGlobalState::Sink`.
2. **`src/storage/oracle_write.cpp` (DuckDB `v1.5.6` + C++11)**:
   - Assign `data.charset_forms[i] = decision.charset_form` inside `ResolveOracleWriteTargetMetadata`, pass `OracleEffectiveCallTimeoutMs(bind_data.settings)` from `OracleWriteInitGlobal`, and forward `bind_data.charset_forms` from `OracleWriteSink` into `OracleWriteGlobalState::Sink`.
   - Replace `AllocateOCIStatement` + `OCIStmtPrepare` with `PrepareOCIStatement` (and refresh `OCI_ATTR_CALL_TIMEOUT` including `0`).
   - On `OCIBindByPos` for text/NCHAR columns where `charset_forms[col_idx] == SQLCS_NCHAR`, set `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` (`ub1`, size `0`) BEFORE `OCI_ATTR_CHARSET_ID = OCI_CHARSET_AL32UTF8` (`ub2`, size `0`).
   - In the `SQLT_ODT` fallback branch (`BindColumn`): guard non-finite timestamps using DuckDB `v1.5.6` static `Timestamp::IsFinite(duck_ts)` (never `duck_ts.IsFinite()`), throwing a clear `InvalidInputException` on `-infinity`/`infinity`.
   - Lower initial string/binary write buffer floor from `4096` to `64` bytes (growing dynamically from measured chunk `max_len`), and replace `std::ostringstream` in `FormatOracleVector()` with `duckdb_fmt::memory_buffer`.
   - Replace `getenv("ORACLE_DEBUG")` with `OracleDebugEnabled()`.
   - Preserve DuckDB `v1.5.6` APIs: `KeywordHelper::WriteQuoted(..., '"')`, `FlatVector::GetData<T>`, `FlatVector::Validity`, `Date::IsFinite`, `Timestamp::IsFinite`.
3. **`src/oracle_pushdown.cpp` (DuckDB `v1.5.6` + C++11)**:
   - Emit `N'...'` string literals (escaping internal single quotes as `''`) when targeting `NCHAR`/`NVARCHAR2`/`NCLOB` columns across `ConstantToSQL` and `TryExtractLike` (`~~`, `like_escape`, `prefix`, `suffix`, `contains`).
   - Remove the dead `"OCI CHARACTER"` check in `CanPushdownLike()`.
   - Replace all 9 `getenv("ORACLE_DEBUG")` calls with `OracleDebugEnabled()`.
   - **Preserve DuckDB `v1.5.6` AST APIs**: keep `expr.type`, `c.value`, `BoundComparisonExpression` (`cmp.left`/`cmp.right`), `Date::IsFinite`, `Timestamp::IsFinite`, `time_part.micros`, and `KeywordHelper::WriteQuoted(..., '"')`.

## Edge Cases & Error Semantics

- **`N'...'` literal replacement**: Requires `OCI_NCHAR_LITERAL_REPLACE_ON` on `OCIEnvNlsCreate` (already backported in `t02`) so Oracle preserves Unicode literals in SQL text even against non-Unicode database character sets.
- **Write bind attribute order**: Always call `OCIAttrSet(..., OCI_ATTR_CHARSET_FORM, &csform, 0, ...)` before `OCI_ATTR_CHARSET_ID` on `NCHAR`/`NVARCHAR2`/`NCLOB` binds.
- **Write handle destruction**: Keep `stmthp` declared after `connection` on `OracleWriteGlobalState`.

## Public-Seam Test Blueprint

- Offline check: `make release && make lint && make test-unit`, plus assert zero remaining `getenv("ORACLE_DEBUG")`, `AllocateOCIStatement`, or `"OCI CHARACTER"` across `src/`.
- Live NCHAR write and pushdown tests are backported in `t11` and `t12` and executed in `t15`.

## Verification

```bash
make release
make lint
make test-unit
python3 -c '
import pathlib
for p in ("src/storage/oracle_write.cpp", "src/oracle_pushdown.cpp"):
    txt = pathlib.Path(p).read_text()
    assert "getenv(\"ORACLE_DEBUG\")" not in txt, p
    assert "WriteQuotedAndEscaped" not in txt, p
assert "OCI CHARACTER" not in pathlib.Path("src/oracle_pushdown.cpp").read_text()
assert "AllocateOCIStatement" not in pathlib.Path("src/storage/oracle_write.cpp").read_text()
print("v1.5.6 write and pushdown verified")
'
```

## Acceptance Criteria

- [ ] `oracle_write.*` propagates `charset_forms`, sets `SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID`, guards `Timestamp::IsFinite(duck_ts)` in the `SQLT_ODT` fallback, starts string buffers at `64`B, formats vectors via `duckdb_fmt::memory_buffer`, and uses `PrepareOCIStatement` + `OracleDebugEnabled()`.
- [ ] `oracle_pushdown.cpp` emits `N'...'` for `NVARCHAR2` across comparisons and LIKE patterns, removes `"OCI CHARACTER"`, uses `OracleDebugEnabled()`, and preserves DuckDB `v1.5.6` expression APIs.
- [ ] `make release`, `make lint`, and `make test-unit` exit `0`.

## Notes & Discoveries

- Double-check `src/oracle_pushdown.cpp` keeps `time_part.micros` (DuckDB `v1.5.6`) rather than `time_part.value` (DuckDB `v2.0.1`).
