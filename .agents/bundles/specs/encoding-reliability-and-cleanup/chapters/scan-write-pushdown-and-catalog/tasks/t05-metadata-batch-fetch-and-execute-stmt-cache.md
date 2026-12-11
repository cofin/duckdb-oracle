---
type: Task
id: "scan-write-pushdown-and-catalog:t05"
chapter_id: scan-write-pushdown-and-catalog
title: "Batch-fetch metadata rows with SQLT_CHR/SQLCS_NCHAR and migrate metadata and oracle_execute to PrepareOCIStatement"
description: "Update QueryWithStringBinds to fetch 64 rows per OCIStmtFetch2 with SQLT_CHR, SQLCS_NCHAR, and JSON/VECTOR 65535B caps, and migrate both QueryWithStringBinds and OracleExecuteFunction to PrepareOCIStatement with DDL cache eviction."
worksheet_format: full
status: draft
state: completed
priority: P1
verification_strategy: regression_tdd
depends_on:
  - "scan-write-pushdown-and-catalog:t01"
read_set:
  - "src/include/oracle_connection.hpp:17-33"
  - "src/oracle_connection.cpp:14-135"
  - "src/oracle_functions.cpp:20-124"
  - "src/include/oracle_type_registry.hpp:103-119"
files:
  - src/include/oracle_connection.hpp
  - src/oracle_connection.cpp
  - src/oracle_functions.cpp
tests: []
estimated_loc: 155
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
  - id: oracle-conn-hdr
    resource: repo:src/include/oracle_connection.hpp::OracleConnection
    title: "Metadata connection wrapper header"
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: "Metadata query execution and fetch loop"
  - id: oracle-funcs
    resource: repo:src/oracle_functions.cpp::OracleExecuteFunction
    title: "Direct DDL/DML execution function"
  - id: research-audit
    resource: repo:.agents/bundles/research/encoding-and-codebase-audit_20261211.md
    title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
tags: [oracle, metadata, encoding, batch-fetch, statement-cache]
completed_at: 2026-12-11T04:59:02Z
---

# Batch-fetch metadata rows with SQLT_CHR/SQLCS_NCHAR and migrate metadata and oracle_execute to PrepareOCIStatement

## Objective & Scope Boundary

Upgrade `OracleConnection::QueryWithStringBinds` to prepare statements via `PrepareOCIStatement`, read `OCI_ATTR_CHAR_SIZE`/`OCI_ATTR_CHARSET_FORM`, cap `SQLT_JSON`/`SQLT_VEC`/`SQLT_LBI`/`SQLT_LVC` at `65535` bytes, define `SQLT_CHR` + `SQLCS_NCHAR` with `OCIDefineArrayOfStruct`, and batch-fetch `64` rows per `OCIStmtFetch2` while preserving partial final batches; simultaneously migrate `OracleExecuteFunction` to `PrepareOCIStatement` with `OCI_STRLS_CACHE_DELETE` on DDL and rejected `SELECT` statements[^oracle-conn-hdr][^oracle-conn][^oracle-funcs][^research-audit].

Out of scope: migrating `src/oracle_scan.cpp` (`t04`), `src/storage/oracle_write.cpp` (`t06`), or retiring `AllocateOCIStatement` / `OCIStmtPrepare` (`t08`).

## Bounded Read Manifest

- `"src/include/oracle_connection.hpp:17-33"`
- `"src/oracle_connection.cpp:14-135"`
- `"src/oracle_functions.cpp:20-124"`
- `"src/include/oracle_type_registry.hpp:103-119"`

## Symbol & Signature Contracts

1. In `src/include/oracle_connection.hpp`:
   - Add private member `idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS;` on `OracleConnection`.
2. In `src/oracle_connection.cpp`:
   - Include `"oracle_connection.hpp"` first, then `"oracle_type_registry.hpp"`, `"oracle_utils.hpp"`, `"duckdb/common/limits.hpp"`, and `"duckdb/common/string_util.hpp"`.
   - Define file-private constant `constexpr ub4 METADATA_FETCH_ROWS = 64;` and helper `ComputeMetadataBufferSize(ub2 data_type, ub2 data_size, ub2 char_len)` inside `namespace { ... }`:
     - Return `NumericLimits<ub2>::Maximum()` (`65535`) for `SQLT_CLOB`, `SQLT_BLOB`, `SQLT_LNG`, `SQLT_LBI`, `SQLT_LVC`, `SQLT_JSON`, and `SQLT_VEC`.
     - Return `ComputeOracleFetchBufferSize(OracleTypeCategory::STANDARD, false, data_size, char_len)` for `SQLT_CHR`, `SQLT_AFC`, `SQLT_VCS`, and `SQLT_AVC`.
     - Return `ComputeOracleFetchBufferSize(OracleTypeCategory::NUMERIC, false, data_size, 0)` (`64`) for numeric, floating, temporal, and interval OCI types (`SQLT_NUM`, `SQLT_VNU`, `SQLT_INT`, `SQLT_UIN`, `SQLT_FLT`, `SQLT_BFLOAT`, `SQLT_BDOUBLE`, `SQLT_IBFLOAT`, `SQLT_IBDOUBLE`, `SQLT_DAT`, `SQLT_ODT`, `SQLT_TIMESTAMP`, `SQLT_TIMESTAMP_TZ`, `SQLT_TIMESTAMP_LTZ`, `SQLT_INTERVAL_YM`, `SQLT_INTERVAL_DS`).
     - For `SQLT_BIN` (`RAW`, formatted by OCI as `2 * data_size` hexadecimal text under `SQLT_CHR`): return `static_cast<ub4>(MinValue<idx_t>(MaxValue<idx_t>(static_cast<idx_t>(data_size) * 2, 64), NumericLimits<ub2>::Maximum()))`.
     - For any other OCI type defined as `SQLT_CHR`: return `ComputeOracleFetchBufferSize(OracleTypeCategory::STANDARD, false, data_size, 0)` (safe `4000`-byte fallback when `data_size == 0`, preventing truncation on unrecognized stringified types).
   - In `OracleConnection::Connect`: capture `call_timeout_ms = OracleEffectiveCallTimeoutMs(settings);` alongside acquiring `conn_handle`.
   - In `OracleConnection::QueryWithStringBinds`:
     - Replace `AllocateOCIStatement` + `OCIStmtPrepare` with `auto stmthp = PrepareOCIStatement(ctx->svchp, ctx->errhp, query, "OCIStmtPrepare2");` (`OCI_DEFAULT` release mode so repeated dictionary queries reuse OCI's statement cache).
     - After `PrepareOCIStatement`, unconditionally set `OCI_ATTR_CALL_TIMEOUT` (`ub4 timeout_ms = static_cast<ub4>(call_timeout_ms)`, including `0`) via `CheckOCIOptionalAttributeORA24315`, `OCI_ATTR_PREFETCH_ROWS = 256` via `CheckOCIError`, and `OCI_ATTR_PREFETCH_MEMORY = 0` via `CheckOCIError` (preventing stale non-zero prefetch memory from a cached `oracle_query` statement).
     - Allocate per-column vectors: `std::vector<std::vector<char>> buffers(param_count);`, `std::vector<ub4> col_buf_sizes(param_count, 0);`, `std::vector<std::vector<ub2>> lengths(param_count);`, `std::vector<std::vector<sb2>> indicators(param_count);`, and `std::vector<OCIDefine *> defines(param_count, nullptr);`.
     - In the describe loop (`1..param_count`):
       - Read `OCI_ATTR_DATA_TYPE` (`ub2`) and `OCI_ATTR_DATA_SIZE` (`ub2`).
       - Read `OCI_ATTR_CHAR_SIZE` (`ub2`, fallback `0` if `OCIAttrGet != OCI_SUCCESS`) and `OCI_ATTR_CHARSET_FORM` (`ub1`, fallback `SQLCS_IMPLICIT` if `OCIAttrGet != OCI_SUCCESS || raw != SQLCS_NCHAR`).
       - Compute `ub4 buf_size = ComputeMetadataBufferSize(data_type, data_size, char_len);` and store `col_buf_sizes[col_idx] = buf_size;`.
       - Resize `buffers[col_idx]` to `static_cast<size_t>(buf_size) * METADATA_FETCH_ROWS`, `indicators[col_idx]` to `METADATA_FETCH_ROWS`, and `lengths[col_idx]` to `METADATA_FETCH_ROWS`.
       - Call `OCIDefineByPos` using `SQLT_CHR` (replacing `SQLT_STR`) with `buffers[col_idx].data()`, `indicators[col_idx].data()`, and `lengths[col_idx].data()`.
       - If `charset_form == SQLCS_NCHAR`, set `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` (`ub1`, size `0`) BEFORE `OCI_ATTR_CHARSET_ID = OCI_CHARSET_AL32UTF8` (`ub2`, size `0`) on `defines[col_idx]` (`OCI_HTYPE_DEFINE`).
       - Call `OCIDefineArrayOfStruct(defines[col_idx], ctx->errhp, buf_size, static_cast<ub4>(sizeof(sb2)), static_cast<ub4>(sizeof(ub2)), 0)`.
     - In the fetch loop:
       - Call `OCIStmtFetch2(stmthp.get(), ctx->errhp, METADATA_FETCH_ROWS, OCI_FETCH_NEXT, 0, OCI_DEFAULT)`.
       - If `status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO && status != OCI_NO_DATA`, call `CheckOCIError(status, ctx->errhp, "OCIStmtFetch2")`.
       - Query `ub4 rows_fetched = 0;` via `OCIAttrGet(..., OCI_ATTR_ROWS_FETCHED, ...)`.
       - Extract all `r = 0..rows_fetched`: for each column `i`, treat `indicators[i][r] == -1` as empty string, throw `IOException` citing `col_buf_sizes[i]` on `ind == -2 || ind > 0`, otherwise append `std::string(buffers[i].data() + (static_cast<size_t>(r) * col_buf_sizes[i]), lengths[i][r])`.
       - Check `if (status == OCI_SUCCESS_WITH_INFO && OCIErrorCodeMatches(ctx->errhp, 1406))` after indicator inspection and throw truncation `IOException`.
       - Break `if (status == OCI_NO_DATA)` AFTER processing the final partial batch.
3. In `src/oracle_functions.cpp`:
   - In `OracleExecuteFunction`:
     - Replace `AllocateOCIStatement` + `OCIStmtPrepare` with `auto stmthp = PrepareOCIStatement(ctx->svchp, ctx->errhp, sql_statement, "Failed to prepare OCI statement", OCI_DEFAULT);`.
     - Immediately after `PrepareOCIStatement`, unconditionally set `OCI_ATTR_CALL_TIMEOUT` (`ub4 call_timeout_ms = static_cast<ub4>(OracleEffectiveCallTimeoutMs(resolved.settings))`, including `0`) via `CheckOCIOptionalAttributeORA24315`.
     - After reading `OCI_ATTR_STMT_TYPE` into `stmt_type`, if `stmt_type == OCI_STMT_CREATE || stmt_type == OCI_STMT_DROP || stmt_type == OCI_STMT_ALTER || stmt_type == OCI_STMT_SELECT`, set `stmthp.get_deleter().release_mode = OCI_STRLS_CACHE_DELETE;` so one-off DDL and rejected `SELECT` statements are evicted from OCI's session statement cache even if `OCIStmtExecute` throws.
     - Keep `FP-OCI-05` (`OCI_COMMIT_ON_SUCCESS`), `RejectOracleWriteInExplicitTransaction`, and Chapter 1's `OracleDebugEnabled()` calls unchanged.

## Edge Cases & Error Semantics

- Metadata queries returning fewer than `64` rows (for example `1` row from `DUAL` or `PRODUCT_COMPONENT_VERSION`, or `12` columns from `ALL_TAB_COLUMNS`) return `OCI_NO_DATA` on the first `OCIStmtFetch2` with `rows_fetched > 0`; extracting all `rows_fetched` rows before breaking prevents silent data loss.
- Metadata queries returning an exact multiple of `64` rows return `OCI_SUCCESS` with `rows_fetched == 64` followed by `OCI_NO_DATA` with `rows_fetched == 0`, exiting without appending empty rows.
- Metadata truncation errors report `col_buf_sizes[i]` (per-cell byte capacity), not `buffers[i].size()` (`64 * col_buf_sizes[i]`).
- `OCIStmtPtr` in `OracleExecuteFunction` and `QueryWithStringBinds` is declared after `conn_handle`, guaranteeing `OCIStmtRelease` runs while `errhp` and `svchp` are alive.
- Non-ASCII schema, table, and column names stored in `ALL_TAB_COLUMNS` or `ALL_OBJECTS` fetch cleanly as UTF-8 via `SQLT_CHR`.

## Public-Seam Test Blueprint

| Case | Input | Expected Output / Error |
| --- | --- | --- |
| Build & static analysis | `make release && make lint` | Clean compile, `clang-format` and `clang-tidy` exit `0` |
| Offline execute & metadata tests | `./build/release/test/unittest "test/unit_tests/test_execute_failures.test"` and `make test-unit` | All 17 unit `.test` files pass without Instant Client installed |
| Partial final metadata batch (`< 64` and `> 64` rows) | `ALL_TAB_COLUMNS`, `ALL_OBJECTS`, `DUAL` | All rows returned intact with reduced `OCIStmtFetch2` round-trips (verified live in Chapter 3) |
| `oracle_execute` DDL eviction & `SELECT` rejection | `CREATE TABLE`, `DROP TABLE`, `SELECT 1 FROM DUAL` | DDL succeeds and evicts statement cache entry; `SELECT` throws `InvalidInputException` and evicts entry |

## Verification

- Format and static analysis: `clang-format --dry-run --Werror src/include/oracle_connection.hpp src/oracle_connection.cpp src/oracle_functions.cpp && make lint`
- Build and offline unit checks: `make release && ./build/release/test/unittest "test/unit_tests/test_execute_failures.test" && make test-unit`

## Acceptance Criteria

- [ ] Maps to R6, R9, and R11 across `oracle_connection.hpp`, `oracle_connection.cpp`, and `oracle_functions.cpp`.
- [ ] `QueryWithStringBinds` caps `SQLT_JSON`, `SQLT_VEC`, `SQLT_LBI`, and `SQLT_LVC` at `65535` bytes, sizes `SQLT_BIN` for hex expansion (`2 * data_size`), uses `SQLT_CHR` + `SQLCS_NCHAR` + `ComputeOracleFetchBufferSize`, sets `OCI_ATTR_PREFETCH_MEMORY = 0`, and fetches `64` rows per `OCIStmtFetch2` preserving partial final batches.
- [ ] Both `QueryWithStringBinds` and `OracleExecuteFunction` prepare via `PrepareOCIStatement` with post-prepare `OCI_ATTR_CALL_TIMEOUT` refresh (including `0`).
- [ ] `OracleExecuteFunction` sets `OCI_STRLS_CACHE_DELETE` for `CREATE`/`DROP`/`ALTER`/`SELECT` statement types.
- [ ] `make release && make lint && make test-unit` exits `0`.

## Notes & Discoveries

- Verified formatting with `clang-format --dry-run --Werror src/include/oracle_connection.hpp src/oracle_connection.cpp src/oracle_functions.cpp` (exit 0) and `clang-tidy` against `build/tidy` on `src/oracle_connection.cpp` and `src/oracle_functions.cpp` with header filter `src/include/oracle_connection.hpp` (exit 0).
- `make lint` invokes `duckdb/Makefile`'s `format_venv` which attempts to install `black==24.*` via pip and fails in the offline sandbox; direct `clang-format` + `clang-tidy` verification was used per `AGENTS.md`.
- `make release` required `CCACHE_DISABLE=1` inside the sandbox because `~/.cache/ccache` is mounted read-only; both `test/unit_tests/test_execute_failures.test` (4 assertions) and `make test-unit` (17/17 passed, 0 skipped) exited `0`.
- Live Oracle 23ai container verification of 64-row partial/full metadata batch fetches and `OCI_STRLS_CACHE_DELETE` DDL/SELECT statement cache eviction is deferred to Chapter 3 integration tests (`make integration`) as planned in the test blueprint.
