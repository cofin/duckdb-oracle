---
type: Task
id: "scan-write-pushdown-and-catalog:t06"
chapter_id: scan-write-pushdown-and-catalog
title: "Fix write NCHAR binds, SQLT_ODT IsFinite, 64B floor, duckdb_fmt vector formatting, and NVARCHAR2 pushdown literals"
description: "Propagate SQLCS_NCHAR on write binds, guard non-finite timestamps in SQLT_ODT fallback, reduce initial write string buffers to 64B, format VECTOR writes via duckdb_fmt::memory_buffer, migrate write statements to PrepareOCIStatement, emit N'...' pushdown literals for NVARCHAR2, and drop dead OCI CHARACTER check."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on:
  - "scan-write-pushdown-and-catalog:t01"
read_set:
  - "src/include/oracle_write.hpp:13-90"
  - "src/storage/oracle_write.cpp:174-285"
  - "src/storage/oracle_write.cpp:361-485"
  - "src/storage/oracle_write.cpp:553-622"
  - "src/storage/oracle_write.cpp:686-735"
  - "src/oracle_pushdown.cpp:23-55"
  - "src/oracle_pushdown.cpp:173-181"
  - "src/oracle_pushdown.cpp:424-487"
files:
  - src/include/oracle_write.hpp
  - src/storage/oracle_write.cpp
  - src/oracle_pushdown.cpp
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
last_verified_at: null
last_verified_commit: null
verification_evidence: null
created_at: 2026-12-11T01:16:07Z
updated_at: 2026-12-11T01:16:07Z
commit: 015fc9f
sources:
  - id: oracle-write-hdr
    resource: repo:src/include/oracle_write.hpp::OracleWriteGlobalState
    title: "Batched INSERT bind data and global state header"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink
    title: "Batched INSERT array bind and vector formatting"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::OraclePushdownComplexFilter
    title: "Complex filter pushdown SQL generation"
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
tags: [oracle, write, pushdown, encoding, performance]
completed_at: 2026-12-11T04:58:55Z
---

# Fix write NCHAR binds, SQLT_ODT IsFinite, 64B floor, duckdb_fmt vector formatting, and NVARCHAR2 pushdown literals

## Objective & Scope Boundary

Deliver all write-path and pushdown encoding, safety, performance, and statement-cache updates. Propagate `SQLCS_NCHAR` to `OCIBindByPos` for `NCHAR`/`NVARCHAR2`/`NCLOB`, guard non-finite timestamps in the `SQLT_ODT` fallback branch, lower initial variable-length write buffers from `4096` to `64` bytes, format `VECTOR` writes with `duckdb_fmt::memory_buffer`, and migrate `OracleWriteGlobalState` to `OCIStmtPtr` + `PrepareOCIStatement`. Emit `N'...'` literals for `NVARCHAR2` pushdown predicates and remove the dead `"OCI CHARACTER"` check in `CanPushdownLike`[^oracle-write-hdr][^oracle-write][^pushdown][^research-audit].

Out of scope: modifying `src/storage/oracle_insert.cpp` (already delegates through `PrepareOracleWriteBindData`, `OracleWriteInitGlobal`, and `OracleWriteSink`), or adding live integration tests (owned by Chapter 3).

## Bounded Read Manifest

- `"src/include/oracle_write.hpp:13-90"`
- `"src/storage/oracle_write.cpp:174-285"`
- `"src/storage/oracle_write.cpp:361-485"`
- `"src/storage/oracle_write.cpp:553-622"`
- `"src/storage/oracle_write.cpp:686-735"`
- `"src/oracle_pushdown.cpp:23-55"`
- `"src/oracle_pushdown.cpp:173-181"`
- `"src/oracle_pushdown.cpp:424-487"`

## Symbol & Signature Contracts

1. In `src/include/oracle_write.hpp`:
   - Add `vector<ub1> charset_forms;` to `OracleWriteBindData`.
   - Update `OracleWriteGlobalState` constructor signature:
     ```cpp
     OracleWriteGlobalState(std::shared_ptr<OracleConnectionHandle> conn, const string &query, idx_t max_batch_size,
                            idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS);
     ```
   - Update `OracleWriteGlobalState::Sink` signature:
     ```cpp
     void Sink(DataChunk &chunk, const vector<string> &column_names, const vector<string> &oracle_types,
               const vector<ub2> &bind_types, const vector<ub1> &charset_forms);
     ```
   - Change `OCIHandlePtr<OCIStmt> stmthp;` to `OCIStmtPtr stmthp;`, strictly preserving `connection` declared BEFORE `stmthp` so `OCIStmtRelease` runs while `ctx->errhp` and `ctx->svchp` are alive.
2. In `src/storage/oracle_write.cpp`:
   - Include `"oracle_write.hpp"` first per `cpp-code`, replace `<iomanip>` and `<sstream>` with `<iterator>`, and confine file-private helpers to `namespace { ... }`.
   - In `PrepareOracleWriteBindData`: resize `data.charset_forms.resize(data.column_types.size(), SQLCS_IMPLICIT);` and assign `data.charset_forms[i] = decision.charset_form;`.
   - In `ResolveOracleWriteTargetMetadata`: assign `data.charset_forms[i] = decision.charset_form;` alongside `data.oracle_types[i]` and `data.bind_types[i]`.
   - In `OracleWriteInitialBufferSize`: return `64` instead of `4096` for variable-length binds (`SQLT_CHR`, `SQLT_BIN`). In `OracleWriteGlobalState::Sink`, initialize `vector<size_t> required_sizes(col_count, 64);` instead of `4096`.
   - In `FormatOracleVector(const vector<double> &values)`: replace `std::ostringstream` with `duckdb_fmt::memory_buffer`:
     ```cpp
     duckdb_fmt::memory_buffer buf;
     buf.push_back('[');
     for (idx_t i = 0; i < values.size(); i++) {
         if (i > 0) {
             buf.push_back(',');
             buf.push_back(' ');
         }
         duckdb_fmt::format_to(std::back_inserter(buf), "{}", values[i]);
     }
     buf.push_back(']');
     return duckdb_fmt::to_string(buf);
     ```
   - In `OracleWriteGlobalState::OracleWriteGlobalState`:
     - Replace `AllocateOCIStatement`, `query_buffer`, and `OCIStmtPrepare` with `stmthp = PrepareOCIStatement(ctx->svchp, ctx->errhp, query, "OCIStmtPrepare2");`.
     - Unconditionally set `OCI_ATTR_CALL_TIMEOUT` (`ub4 timeout_ms = static_cast<ub4>(call_timeout_ms)`, including `0`) via `CheckOCIOptionalAttributeORA24315`.
   - In `OracleWriteInitGlobal`: pass `OracleEffectiveCallTimeoutMs(data.settings)` as the fourth argument to `make_uniq<OracleWriteGlobalState>(...)`, and preserve Chapter 1's `OracleDebugEnabled()` call.
   - In `OracleWriteSink`: pass `data.charset_forms` into `gstate.Sink(input, data.column_names, data.oracle_types, data.bind_types, data.charset_forms)`.
   - In `OracleWriteGlobalState::Sink` (`need_rebind` loop): after `OCIBindByPos` and before `OCIBindArrayOfStruct`, when `bind_type == SQLT_CHR && col_idx < charset_forms.size() && charset_forms[col_idx] == SQLCS_NCHAR`, set `ub1 csform = SQLCS_NCHAR;` with `OCI_ATTR_CHARSET_FORM` (`size = 0`) BEFORE `ub2 csid = OCI_CHARSET_AL32UTF8;` with `OCI_ATTR_CHARSET_ID` (`size = 0`) on `col_buf.bind_handle` (`OCI_HTYPE_BIND`).
   - In `OracleWriteGlobalState::BindColumn` (`SQLT_ODT` fallback `else` branch): immediately after `timestamp_t duck_ts = val.GetValueUnsafe<timestamp_t>();`, check `if (!duck_ts.IsFinite())` and throw `InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP", column_name.c_str())`.
3. In `src/oracle_pushdown.cpp`:
   - Place file-private helpers inside `namespace { ... }` per `cpp-code`.
   - Add helper `IsNationalCharOracleType(const string &oracle_type_name)` returning `true` when trimmed uppercase `oracle_type_name` equals `"NVARCHAR2"`, `"NCHAR"`, `"NATIONAL CHAR"`, or `"NATIONAL CHARACTER"`.
   - Update `OracleQuoteStringLiteral(const string &value, bool national = false)` to prefix `"N"` when `national` is true (`N'...'` with `'` escaped as `''`).
   - In `ConstantToSQL` (`LogicalTypeId::VARCHAR`): retain the empty-string rejection (`if (str_val.empty()) return false;`) and return `OracleQuoteStringLiteral(str_val, IsNationalCharOracleType(oracle_type_name))`.
   - In `CanPushdownLike`: remove dead `|| oracle_type == "OCI CHARACTER"`, keeping `"VARCHAR2"`, `"NVARCHAR2"`, and `"VARCHAR"`.
   - In `TryExtractLike`: resolve `oracle_type = col_idx < oracle_type_names.size() ? oracle_type_names[col_idx] : string()` and `const bool is_national = IsNationalCharOracleType(oracle_type);`:
     - `~~`: call `ConstantToSQL(*children[1], pattern_sql, oracle_type)`.
     - `like_escape`: call `ConstantToSQL(*children[1], pattern_sql, oracle_type)` and `OracleQuoteStringLiteral(escape_value, is_national)`.
     - `prefix` / `suffix` / `contains`: call `OracleQuoteStringLiteral(escaped, is_national)` and `OracleQuoteStringLiteral("\\", is_national)`.
   - Preserve Chapter 1's `OracleDebugEnabled()` calls and `FP-DDB-01` invariants.

## Edge Cases & Error Semantics

- Non-finite timestamps cast from `VARCHAR` or `TIMESTAMP_MS`/`TIMESTAMP_NS` into an Oracle `DATE` (`SQLT_ODT` fallback) now throw `InvalidInputException` instead of invoking `Timestamp::Convert` on sentinel infinity values.
- Write chunks with short strings (`<= 64` bytes) allocate `64 * max_batch_size` bytes per column instead of `4096 * max_batch_size`; chunks with longer values grow and rebind automatically up to `65535` bytes (`FP-OCI-02`), while values `> 65535` bytes continue throwing `InvalidInputException`.
- Binary binds (`SQLT_BIN`) never receive `OCI_ATTR_CHARSET_FORM`/`OCI_ATTR_CHARSET_ID` attributes.
- Numeric writes (`FLOAT`/`DOUBLE` to `NUMBER`) keep binding via shortest decimal text (`SQLT_CHR` via `duckdb_fmt::format`, rejecting `NaN`/`Infinity`) unless targeting `BINARY_FLOAT`/`BINARY_DOUBLE`.
- `NVARCHAR2` `WHERE` predicates (`=`, `<>`, `<`, `<=`, `>`, `>=`, `BETWEEN`, `IN`, `LIKE`, `prefix`, `suffix`, `contains`) emit `N'...'` literals that OCI translates via Chapter 1's `OCI_NCHAR_LITERAL_REPLACE_ON`, while empty string literals `''` stay residual in DuckDB.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean compile, `clang-format` and `clang-tidy` exit `0` |
| Offline pushdown & write tests | `./build/release/test/unittest "test/unit_tests/test_filter_pushdown.test"` and `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |
| `NCHAR`/`NVARCHAR2`/`NCLOB` write & pushdown | Polish diacritics and 4-byte emoji `INSERT` + `WHERE` | Exact round-trip and `N'...'` SQL in `oracle_debug_last_query()` (verified live in Chapter 3) |
| Non-finite timestamp write via fallback | `INSERT INTO date_table VALUES ('infinity')` | Throws `InvalidInputException` cleanly instead of corrupting `OCIDate` |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_write.hpp src/storage/oracle_write.cpp src/oracle_pushdown.cpp && make lint`
- Build and offline unit checks: `make release && ./build/release/test/unittest "test/unit_tests/test_filter_pushdown.test" && make test-unit`

## Acceptance Criteria

- [x] Maps to R6, R10, and R11 across `oracle_write.hpp`, `oracle_write.cpp`, and `oracle_pushdown.cpp`.
- [x] Write binds targeting `NCHAR`/`NVARCHAR2`/`NCLOB` set `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873`.
- [x] `SQLT_ODT` fallback checks `duck_ts.IsFinite()`, initial write string/binary buffers start at `64` bytes, and `FormatOracleVector` uses `duckdb_fmt::memory_buffer` with `<iomanip>`/`<sstream>` removed.
- [x] `OracleWriteGlobalState::stmthp` is `OCIStmtPtr` declared after `connection` and prepared via `PrepareOCIStatement` with post-prepare `OCI_ATTR_CALL_TIMEOUT`.
- [x] `src/oracle_pushdown.cpp` emits `N'...'` literals for `NVARCHAR2` across `ConstantToSQL` and `TryExtractLike` and removes the dead `"OCI CHARACTER"` check.
- [x] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verified offline build, formatting, static analysis, and unit tests:
  - `CCACHE_DISABLE=1 make release` exited `0` (sandbox mounts `~/.cache/ccache` read-only).
  - `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && CCACHE_DISABLE=1 make tidy-check` exited `0` across all 16 translation units (`make lint`'s `format-check` sub-target attempts `pip install black==24.*` which is blocked in the offline sandbox; `AGENTS.md` designates direct `clang-format` + `make tidy-check` as the offline equivalent).
  - `./build/release/test/unittest "test/unit_tests/test_filter_pushdown.test"` (7 assertions, 1 test case) and `make test-unit` (17/17 passed, 0 skipped) exited `0` without Oracle Instant Client installed.
- Live Oracle 23ai round-trip verification of `NCHAR`/`NVARCHAR2`/`NCLOB` writes, non-finite `SQLT_ODT` fallback rejection, and `N'...'` pushdown SQL is deferred to Chapter 3 (`tests-ci-docs-and-knowledge`).
