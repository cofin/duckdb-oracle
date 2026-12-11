---
type: Task
id: "scan-write-pushdown-and-catalog:t04"
chapter_id: scan-write-pushdown-and-catalog
title: "Migrate scan path to SQLT_CHR, SQLCS_NCHAR, compact sizing, hoisted dispatch, full Equals, and PrepareOCIStatement"
description: "Propagate charset_forms on OracleBindData, read OCI_ATTR_CHARSET_FORM, switch defines to SQLT_CHR with ComputeOracleFetchBufferSize and hoisted PopulateOracleOutputColumn, complete OracleBindData::Equals with OracleSettings::operator==, drop dead TO_CHAR check, and migrate scan statements to OCIStmtPtr + PrepareOCIStatement."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on:
  - "scan-write-pushdown-and-catalog:t01"
  - "scan-write-pushdown-and-catalog:t02"
read_set:
  - "src/include/oracle_settings.hpp:27-53"
  - "src/include/oracle_table_function.hpp:17-72"
  - "src/oracle_scan.cpp:64-95"
  - "src/oracle_scan.cpp:138-318"
  - "src/oracle_scan.cpp:392-424"
  - "src/oracle_scan.cpp:547-759"
files:
  - src/include/oracle_settings.hpp
  - src/include/oracle_table_function.hpp
  - src/oracle_scan.cpp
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
last_verified_at: null
last_verified_commit: null
verification_evidence: null
created_at: 2026-12-11T01:16:07Z
updated_at: 2026-12-11T02:02:00Z
commit: 015fc9f
sources:
  - id: settings-hdr
    resource: repo:src/include/oracle_settings.hpp::OracleSettings
    title: "Oracle settings definition"
  - id: table-func-hdr
    resource: repo:src/include/oracle_table_function.hpp::OracleBindData
    title: "Scan bind data and global scan state definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan bind, define buffer sizing, and fetch loop"
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
tags: [oracle, scan, encoding, performance, statement-cache]
completed_at: 2026-12-11T04:59:39Z
---

# Migrate scan path to SQLT_CHR, SQLCS_NCHAR, compact sizing, hoisted dispatch, full Equals, and PrepareOCIStatement

## Objective & Scope Boundary

Update the `oracle_scan` and `oracle_query` bind, init, and fetch paths to read `OCI_ATTR_CHARSET_FORM`, size define buffers via `ComputeOracleFetchBufferSize` with `SQLT_CHR` and `SQLCS_NCHAR`, and delegate row extraction to `PopulateOracleOutputColumn`. Compare all semantic bind fields in `OracleBindData::Equals`, remove the dead `TO_CHAR` pushdown check in `OracleQueryBind`, and migrate `OracleScanState::stmt`, `OracleBindInternal`, and `OracleInitGlobal` to unique-ownership `OCIStmtPtr` via `PrepareOCIStatement`[^settings-hdr][^table-func-hdr][^oracle-scan][^research-audit].

Out of scope: modifying `src/storage/oracle_table_entry.cpp` or internalizing `OracleBindInternal` (owned by `t07`), retiring legacy `AllocateOCIStatement` / `AllocateSharedOCIStatement` / `OCIStmtPrepare` (owned by `t08`), or retiring `SetOracleOutputValue` / header-public `OracleConversionContext` (owned by `t09`).

## Bounded Read Manifest

- `"src/include/oracle_settings.hpp:27-53"`
- `"src/include/oracle_table_function.hpp:17-72"`
- `"src/oracle_scan.cpp:64-95"`
- `"src/oracle_scan.cpp:138-318"`
- `"src/oracle_scan.cpp:392-424"`
- `"src/oracle_scan.cpp:547-759"`

## Symbol & Signature Contracts

1. In `src/include/oracle_settings.hpp`:
   - Add inline `operator==` and `operator!=` on `OracleSettings` comparing all 16 fields (`enable_pushdown`, `prefetch_rows`, `prefetch_memory`, `array_size`, `connection_cache`, `connection_limit`, `debug_show_queries`, `call_timeout_ms`, `stmt_cache_size`, `lazy_schema_loading`, `metadata_object_types`, `metadata_result_limit`, `use_current_schema`, `enable_spatial_types`, `number_as`, `attach_overridden_keys`).
2. In `src/include/oracle_table_function.hpp`:
   - Include `"oracle_utils.hpp"` for `OCIStmtPtr`.
   - Add `vector<ub1> charset_forms;` to `OracleBindData` alongside `oci_sizes`.
   - Change `OracleScanState::stmt` from `std::shared_ptr<OCIStmt>` to `OCIStmtPtr` while preserving member order (`conn_handle` declared before `stmt`) so `stmt` runs `OCIStmtRelease` before `conn_handle` returns the context to the pool.
3. In `src/oracle_scan.cpp`:
   - Place file-private helpers (`TryGetParamStringAttr`, `SplitTopLevelSelectExpressions`, `BuildOutputColumnMapping`, plus `ApplyScanStatementAttributes` and `ApplyNCharDefineAttributes`) inside `namespace { ... }` per `cpp-code`.
   - `ApplyScanStatementAttributes(OCIStmt *stmt, OCIError *errhp, const OracleSettings &settings)`:
     - Unconditionally set `OCI_ATTR_CALL_TIMEOUT` (`ub4 call_timeout_ms = static_cast<ub4>(OracleEffectiveCallTimeoutMs(settings))`, including `0`) via `CheckOCIOptionalAttributeORA24315`.
     - Set `OCI_ATTR_PREFETCH_ROWS` (`OracleEffectivePrefetchRows(settings)`) via `CheckOCIError`.
     - Unconditionally set `OCI_ATTR_PREFETCH_MEMORY` (`ub4 prefetch_mem = static_cast<ub4>(OracleEffectivePrefetchMemory(settings))`, including `0`) via `CheckOCIError`.
   - `ApplyNCharDefineAttributes(OCIDefine *define, OCIError *errhp)`:
     - Set `ub1 csform = SQLCS_NCHAR;` with `OCI_ATTR_CHARSET_FORM` (`size = 0`) BEFORE `ub2 csid = OCI_CHARSET_AL32UTF8;` with `OCI_ATTR_CHARSET_ID` (`size = 0`) on `OCI_HTYPE_DEFINE`.
   - `OracleBindData::Copy()`: copy `charset_forms`.
   - `OracleBindData::Equals(const FunctionData &other) const`: compare `connection_string`, `wallet_path`, `base_query`, `query`, `direct_from_sql`, `direct_select_list_sql`, `pushdown_clauses`, `charset_forms`, and `settings`.
   - `OracleBindInternal`:
     - Clear `result->charset_forms`.
     - Replace `AllocateSharedOCIStatement` + `OCIStmtPrepare` with `auto stmt = PrepareOCIStatement(ctx->svchp, ctx->errhp, result->query, "Failed to prepare OCI statement");`, then call `ApplyScanStatementAttributes(stmt.get(), ctx->errhp, result->settings)`.
     - Inside the describe loop (`1..param_count`):
       - Read `ub1 raw_charset_form = SQLCS_IMPLICIT;` (`OCI_ATTR_CHARSET_FORM`, non-fatal fallback `SQLCS_IMPLICIT` if `OCIAttrGet != OCI_SUCCESS`); normalize `ub1 charset_form = (raw_charset_form == SQLCS_NCHAR) ? SQLCS_NCHAR : SQLCS_IMPLICIT;`.
       - Populate `type_metadata.charset_form = charset_form;`.
       - After `ResolveOciDescribe` and `ValidateSupported`: compute `const bool rewrites = decision.RequiresQueryRewrite(conversion_version);`, push `ComputeOracleFetchBufferSize(decision.category, rewrites, data_size, char_len)` into `result->oci_sizes`, and push `rewrites ? SQLCS_IMPLICIT : decision.charset_form` into `result->charset_forms`. Remove the legacy `col_size` and `IsLargeOracleCategory` override lines.
   - `OracleQueryBind`: delete the dead `TO_CHAR` loop (`lines 416-421`).
   - `OracleInitGlobal`:
     - Replace `AllocateSharedOCIStatement` + `OCIStmtPrepare` with `state->stmt = PrepareOCIStatement(ctx->svchp, ctx->errhp, state->executed_query, "Failed to prepare OCI statement");`, then call `ApplyScanStatementAttributes(state->stmt.get(), ctx->errhp, bind.settings)`.
     - Switch dummy `SELECT 1` define (`active_bind_cols.empty()`) from `SQLT_STR` to `SQLT_CHR` (`dummy_size = 16`).
     - In the active column loop:
       - Compute `ub4 size = (bind_col_idx < bind.oci_sizes.size() && bind.oci_sizes[bind_col_idx] > 0) ? MinValue<ub4>(bind.oci_sizes[bind_col_idx], NumericLimits<ub2>::Maximum()) : 4000;` (removing `* 4` and `if (size < 4000) size = 4000;`).
       - Use `SQLT_BIN` for `LogicalTypeId::BLOB` and `SQLT_CHR` for all other columns (replacing `SQLT_STR`).
       - Resize `state->buffers[active_idx]` to `static_cast<size_t>(size) * static_cast<size_t>(state->fetch_size)`.
       - After `OCIDefineByPos` and before `OCIDefineArrayOfStruct`, when `type == SQLT_CHR && bind_col_idx < bind.charset_forms.size() && bind.charset_forms[bind_col_idx] == SQLCS_NCHAR`, call `ApplyNCharDefineAttributes(state->defines[active_idx], state->err)`.
   - `OracleQueryFunction`:
     - Replace the per-row loop (`lines 742-751`) with one call to `PopulateOracleOutputColumn(context, output_vector, rows_fetched, col_buf, element_size, inds, lens, target_type, column_name, oracle_type);`.
     - Preserve indicator truncation checks (`ind == -2 || ind > 0` before `OCI_SUCCESS_WITH_INFO` + `ORA-01406`) and `output.SetChildCardinality(rows_fetched)`.
     - Preserve Chapter 1's `OracleDebugEnabled()` calls and unconditionally enabled `OCI_ATTR_VECTOR_DATA_FORMAT` handling.

## Edge Cases & Error Semantics

- Setting `OCI_ATTR_CALL_TIMEOUT`, `OCI_ATTR_PREFETCH_ROWS`, and `OCI_ATTR_PREFETCH_MEMORY` AFTER `PrepareOCIStatement` ensures a cached statement handle never inherits stale timeout or prefetch values from a previous query with different DuckDB settings.
- `OCIAttrGet` for `OCI_ATTR_CHARSET_FORM` may return an error on non-character or ADT columns; treating non-`OCI_SUCCESS` as `SQLCS_IMPLICIT` prevents false failures on `NUMBER`, `DATE`, `VECTOR`, or `SDO_GEOMETRY` columns.
- `OracleQueryBind` no longer disables pushdown on columns whose identifier happens to contain `"TO_CHAR"`.
- `OracleBindData::Equals` distinguishes scans differing only in `settings`, `direct_from_sql`, `pushdown_clauses`, or `charset_forms`.
- `SQLT_CHR` defines (`OracleInitGlobal`) and `PopulateOracleOutputColumn` dispatch (`OracleQueryFunction`) land atomically in this task so non-BLOB columns switch from legacy `SQLT_STR` + `SetOracleOutputValue` to exact `return_lens` byte counts in one commit, eliminating `ORA-01406` NUL overflow at `65535` bytes and on `VARCHAR2(1000 CHAR)` holding 4-byte UTF-8 characters.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean C++17 compile, `clang-format` and `clang-tidy` exit `0` |
| Offline scan/query unit surface | `./build/release/test/unittest "test/unit_tests/test_query_function.test"` and `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |
| `VARCHAR2(N CHAR)` 4-byte boundary & `NCHAR`/`NVARCHAR2`/`NCLOB` scan | Live `oracle_query`/`oracle_scan` | Exact UTF-8 bytes without `ORA-01406` (verified live in Chapter 3) |
| Compact scan buffers & hoisted dispatch | Narrow `NUMBER`/`DATE` scans | `scan_buffer_bytes` drops to `64B * fetch_size` per scalar column; `DECIMAL` and `BLOB` outputs match exact values |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_settings.hpp src/include/oracle_table_function.hpp src/oracle_scan.cpp && make lint`
- Build and offline unit checks: `make release && ./build/release/test/unittest "test/unit_tests/test_query_function.test" && make test-unit`

## Acceptance Criteria

- [ ] Maps to R6, R7, R8, R9, and R11 across `oracle_settings.hpp`, `oracle_table_function.hpp`, and `oracle_scan.cpp`.
- [ ] `OracleBindInternal` reads `OCI_ATTR_CHARSET_FORM` (`ub1`), computes final `oci_sizes` via `ComputeOracleFetchBufferSize`, and stores `charset_forms`.
- [ ] `OracleInitGlobal` uses `SQLT_CHR` (with `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` before `OCI_ATTR_CHARSET_ID = 873`), reads final `oci_sizes` without `* 4` or `4000`-byte floor, and uses `OCIStmtPtr` + `PrepareOCIStatement` with post-prepare attribute refresh.
- [ ] `OracleQueryFunction` calls `PopulateOracleOutputColumn` and retains `output.SetChildCardinality(rows_fetched)`.
- [ ] `OracleBindData::Equals` compares all semantic fields including `settings`, `pushdown_clauses`, and `charset_forms`, and `OracleQueryBind` drops the dead `TO_CHAR` check.
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Added inline `OracleSettings::operator==` and `operator!=` comparing all 16 fields in `src/include/oracle_settings.hpp`.
- Added `vector<ub1> charset_forms` to `OracleBindData`, switched `OracleScanState::stmt` to `OCIStmtPtr` (preserving declaration after `conn_handle` so `OCIStmtRelease` runs before returning the connection to the pool), and included `"oracle_utils.hpp"` in `src/include/oracle_table_function.hpp`.
- Updated `src/oracle_scan.cpp`: moved file-private helpers into an anonymous namespace, added `ApplyScanStatementAttributes` (unconditional post-prepare refresh of `OCI_ATTR_CALL_TIMEOUT`, `OCI_ATTR_PREFETCH_ROWS`, and `OCI_ATTR_PREFETCH_MEMORY`) and `ApplyNCharDefineAttributes` (`SQLCS_NCHAR` before `OCI_CHARSET_AL32UTF8`), copied `charset_forms` in `OracleBindData::Copy`, expanded `OracleBindData::Equals` to compare all semantic fields, read `OCI_ATTR_CHARSET_FORM` and sized buffers with `ComputeOracleFetchBufferSize` in `OracleBindInternal`, removed the dead `TO_CHAR` check in `OracleQueryBind`, migrated bind and init statements to `PrepareOCIStatement` + `SQLT_CHR` without `* 4` or `4000`-byte floor, and delegated fetch conversion in `OracleQueryFunction` to `PopulateOracleOutputColumn` while retaining indicator checks and `output.SetChildCardinality(rows_fetched)`.
- Caveats / unverified paths:
  - Live Oracle verification of `VARCHAR2(N CHAR)` 4-byte UTF-8 boundaries, `NCHAR`/`NVARCHAR2`/`NCLOB` round-trips, compact scalar `scan_buffer_bytes`, and cached statement attribute refreshes is deferred to Chapter 3 (`make integration` with Oracle 23ai container).
  - In the offline sandbox environment, `make release` required `CCACHE_DISABLE=1` (read-only `~/.cache/ccache`), and `make lint` (`format-check`) failed trying to pip-install `black==24.*`; verified equivalent `clang-format --dry-run --Werror src/*.cpp src/storage/*.cpp src/include/*.hpp && CCACHE_DISABLE=1 make tidy-check` (all 16 files clean), `CCACHE_DISABLE=1 make release`, `./build/release/test/unittest "test/unit_tests/test_query_function.test"` (3 assertions passed), and `make test-unit` (17 passed, 0 skipped).
