---
type: Research
title: "Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit"
description: "Root-cause analysis of Polish diacritic corruption in GitHub issue #50, sibling correctness and concurrency bugs, performance and dead-code cleanup items, test stack verification, and multi-track DuckDB community extension release strategy."
status: stable
tags: [research, oracle, oci, encoding, utf8, performance, cleanup, release]
generated:
  by: agent:bb-scout
  at: 2026-12-11T01:00:00Z
verified:
  - by: agent:bb-scout
    at: 2026-12-11T01:00:00Z
    commit: f6e771d
sources:
  - id: gh-50
    resource: https://github.com/cofin/duckdb-oracle/issues/50
    title: "GitHub Issue #50: containing Polish diacritical"
  - id: gh-51
    resource: https://github.com/cofin/duckdb-oracle/issues/51
    title: "GitHub Issue #51: require manual approval before publishing releases"
  - id: gh-52
    resource: https://github.com/cofin/duckdb-oracle/pull/52
    title: "GitHub PR #52: require approval before publishing Oracle extensions"
  - id: oci-api-hdr
    resource: repo:src/include/oracle_oci_api.hpp
    title: "In-tree OCI C ABI declarations and constants"
  - id: oci-api-cpp
    resource: repo:src/oracle_oci_api.cpp::EnsureOCILoaded
    title: "Lazy runtime OCI symbol resolver"
  - id: conn-mgr
    resource: repo:src/oracle_connection_manager.cpp::OracleConnectionManager::GetOrCreateEnv
    title: "OCI environment creation, session NLS setup, and connection pool"
  - id: conn-mgr-hdr
    resource: repo:src/include/oracle_connection_manager.hpp::OracleConnectionPool
    title: "Connection pool state and key definitions"
  - id: oracle-scan
    resource: repo:src/oracle_scan.cpp::OracleInitGlobal
    title: "Scan bind, buffer sizing, OCIDefineByPos, and fetch loop"
  - id: type-conv
    resource: repo:src/oracle_type_conversion.cpp::RawSlice
    title: "OCI string/binary slicing and DuckDB vector population"
  - id: type-reg
    resource: repo:src/oracle_type_registry.cpp::OracleTypeRegistry::ResolveOciDescribe
    title: "Oracle datatype metadata and OCI describe registry"
  - id: oracle-conn
    resource: repo:src/oracle_connection.cpp::OracleConnection::QueryWithStringBinds
    title: "Metadata query execution and single-row fetch loop"
  - id: oracle-write
    resource: repo:src/storage/oracle_write.cpp::OracleWriteGlobalState::Sink
    title: "Batched INSERT array bind and vector formatting"
  - id: pushdown
    resource: repo:src/oracle_pushdown.cpp::ConstantToSQL
    title: "Complex filter pushdown SQL generation"
  - id: catalog-state
    resource: repo:src/storage/oracle_catalog.cpp::OracleCatalogState::DetectOracleVersionInternal
    title: "Catalog version detection, cache clearing, and state registry"
  - id: table-entry
    resource: repo:src/storage/oracle_table_entry.cpp::OracleTableEntry::GetScanFunction
    title: "Attached table scan binding and metadata hydration"
  - id: oracle-utils
    resource: repo:src/include/oracle_utils.hpp::HasDuplicateColumnNames
    title: "OCI handle deleters, error helpers, and utility functions"
  - id: test-harness
    resource: repo:scripts/test_integration.sh
    title: "Containerized SQLLogicTest runner and Oracle Free container config"
  - id: oci-nls-docs
    resource: https://docs.oracle.com/en/database/oracle/oracle-database/23/lnoci/
    title: "Oracle 23ai Call Interface Programmer's Guide (OCIEnvNlsCreate, OCI_ATTR_CHARSET_FORM, OCI_ATTR_CHAR_USED)"
---

# Issue #50 Character Encoding, Sibling Bugs, Performance & Release Audit

<!-- truth: start -->
- Issue #50 (corrupted Polish diacritics `ąśćżźęółć`) happens because `OracleConnectionManager::GetOrCreateEnv()` calls `OCIEnvCreate` with no client charset instead of `OCIEnvNlsCreate(..., 873, 873)` (`AL32UTF8`), so unset `NLS_LANG` defaults to 7-bit `US7ASCII` and non-UTF-8 locales emit invalid UTF-8 into DuckDB `VARCHAR` vectors[^gh-50][^conn-mgr][^oci-nls-docs].
- National character columns (`NCHAR`, `NVARCHAR2`, `NCLOB`) lack `OCI_ATTR_CHARSET_FORM` (`32`, `ub1`) set to `SQLCS_NCHAR` (`2`) on defines and binds, and pushdown emits unprefixed `'...'` literals without `OCI_NCHAR_LITERAL_REPLACE_ON` (`0x00400000`) or `NLS_SORT = 'BINARY'` session normalization[^oracle-scan][^oracle-write][^pushdown][^oci-nls-docs].
- Critical sibling bug: `RawSlice()` strips trailing `0x00` bytes on `LogicalTypeId::BLOB` (`SQLT_BIN`), silently truncating any `BLOB`, `RAW`, or `LONG RAW` value ending in `0x00`[^type-conv].
- High sibling bugs: `DetectOracleVersionInternal()` puts `V$INSTANCE` and `PRODUCT_COMPONENT_VERSION` in one `try` block so non-DBA `ORA-00942` skips the fallback permanently; `ClearCaches()` erases `ATTACH`-pinned `current_schema`; `~OracleConnectionHandle()` reads non-atomic `pool->stale` outside `pool->lock`; and 14 uncached `getenv("ORACLE_DEBUG")` calls race with `ScopedTnsAdmin` `setenv("TNS_ADMIN")`[^catalog-state][^conn-mgr].
- Test stack uses DuckDB's C++ `unittest` SQLLogicTest runner plus `scripts/test_integration.sh` (`gvenzl/oracle-free:23-slim`, Instant Client `23.26.2.0.0`); `pytest` and `pytest-databases` are not used in this repository[^test-harness].
- Upstream `duckdb/community-extensions` actively builds and deploys `ref` (`v2.0.1`) and `variegata` (`v1.5.6`), while `andium` (`v1.4.5`) and `ref_next` are disabled (`if: false`); only `main` (`v2.0.1`) and `feat/duckdb-v1.5.6` (`v1.5.6`) should be released and submitted.
<!-- truth: end -->

## Question & Scope

Investigate open GitHub issues on `cofin/duckdb-oracle` ([#50](https://github.com/cofin/duckdb-oracle/issues/50) and [#51](https://github.com/cofin/duckdb-oracle/issues/51) / PR [#52](https://github.com/cofin/duckdb-oracle/pull/52)), find related encoding and correctness defects across the extension, identify performance, code-smell, and dead-code cleanup opportunities while honoring documented false-positive suppressions (`FP-OCI-01`..`FP-OCI-05`, `FP-DDB-01`..`FP-DDB-05`), confirm whether `pytest-databases` is used, and determine which older DuckDB tracks upstream `duckdb/community-extensions` still builds.

## Verified Findings

### 1. Issue #50 Root Cause & Encoding Gaps

| Priority | Finding | Code / Primary Evidence | Fix Direction |
| :--- | :--- | :--- | :--- |
| Critical | **Missing UTF-8 OCI environment (`OCIEnvCreate` -> `US7ASCII`)**: `GetOrCreateEnv()` calls `OCIEnvCreate` without a client charset; `OCIEnvNlsCreate` is absent from `oracle_oci_api.hpp/.cpp`. When `NLS_LANG` is unset, OCI defaults to 7-bit `US7ASCII`, corrupting `ąśćżźęółć` into ASCII fallbacks or `?`. When `NLS_LANG` sets a Windows/single-byte locale (for example `EE8MSWIN1250`), OCI delivers non-UTF-8 bytes straight into DuckDB `VARCHAR` vectors. | `src/oracle_connection_manager.cpp:180`, `src/include/oracle_oci_api.hpp:172`, `src/oracle_oci_api.cpp:168`[^conn-mgr][^oci-api-hdr][^oci-api-cpp][^oci-nls-docs] | Declare and lazily load `OCIEnvNlsCreate`; initialize with `charset = 873` (`AL32UTF8`) and `ncharset = 873` (`AL32UTF8`), plus `OCI_NCHAR_LITERAL_REPLACE_ON` (`0x00400000`). Avoid `871` (`UTF8` legacy 3-byte CESU-8) and `2000` (`AL16UTF16`, invalid for client env init). Both charset args must be non-zero to avoid `ORA-24820`. |
| Critical | **Missing `SQLCS_NCHAR` on `NCHAR` / `NVARCHAR2` / `NCLOB`**: `OracleBindInternal` never reads `OCI_ATTR_CHARSET_FORM` (`32`, `ub1`), `ResolveOciDescribe` collapses `NCHAR`/`NVARCHAR2`/`NCLOB` into `CHAR`/`VARCHAR2`/`CLOB`, and neither `OCIDefineByPos` nor `OCIBindByPos` sets `OCI_ATTR_CHARSET_FORM = SQLCS_NCHAR` (`2`). On databases whose primary charset is non-Unicode (such as `WE8MSWIN1252` or `US7ASCII`) with `AL16UTF16` national charset, national character data routes through `SQLCS_IMPLICIT` (`1`) and loses diacritics. | `src/oracle_scan.cpp:216-265,646`, `src/oracle_type_registry.cpp:260-300`, `src/oracle_connection.cpp:101`, `src/storage/oracle_write.cpp:594`[^oracle-scan][^type-reg][^oracle-conn][^oracle-write][^oci-nls-docs] | Read `OCI_ATTR_CHARSET_FORM` (`ub1`) during describe, preserve national charset metadata across bind/catalog/write paths, and call `OCIAttrSet(..., OCI_ATTR_CHARSET_FORM, &csform, 0, ...)` with `SQLCS_NCHAR` (`2`) on defines and binds targeting `NCHAR`/`NVARCHAR2`/`NCLOB`. |
| High | **`NVARCHAR2` pushdown literals & linguistic `NLS_SORT` mismatch**: `ConstantToSQL` emits unprefixed `'...'` literals for `NVARCHAR2` (which convert through the DB charset on non-UTF-8 DBs), and `CreateConnection` omits `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` from `ALTER SESSION SET`. Because `OCIEnvNlsCreate` overrides charset but preserves `NLS_LANG` language/territory (such as `POLISH_POLAND`), Oracle can apply linguistic collation where `'ą' < 'b'`, disagreeing with DuckDB binary UTF-8 ordering on pushed `<`/`>`/`BETWEEN` predicates. | `src/oracle_pushdown.cpp:27-50,173-180`, `src/oracle_connection_manager.cpp:420-424`[^pushdown][^conn-mgr] | Emit `N'...'` for `NVARCHAR2` literals (enabled by `OCI_NCHAR_LITERAL_REPLACE_ON`) or keep non-ASCII `NVARCHAR2` predicates residual in DuckDB; add `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'` to session initialization. |
| High | **UTF-8 buffer sizing & `SQLT_STR` off-by-1 NUL overflow**: `OracleBindInternal` ignores `OCI_ATTR_CHAR_USED` (`285`, `ub1`) and takes `char_len ? char_len : data_size` rather than `MaxValue(char_len, data_size)`. `OracleInitGlobal` computes `size = oci_sizes[idx] * 4` without `+ 1` for `SQLT_STR`'s trailing NUL, so a `VARCHAR2(1000 CHAR)` column holding 1000 4-byte UTF-8 characters (4000 bytes) overflows a 4000-byte `SQLT_STR` buffer (`ORA-01406`). `QueryWithStringBinds` ignores `OCI_ATTR_CHAR_SIZE`/`OCI_ATTR_CHAR_USED`/`OCI_ATTR_CHARSET_FORM` and omits `SQLT_JSON`/`SQLT_VEC` from its `65535`-byte cap. | `src/oracle_scan.cpp:243-250,621-650`, `src/oracle_connection.cpp:87-105`[^oracle-scan][^oracle-conn][^oci-nls-docs] | Prefer `SQLT_CHR` (non-NUL-terminated, exact byte length in `return_lens`, preserving embedded `\0` and freeing 1 byte at the 65535-byte cap) or add `+ 1` for `SQLT_STR`. Read `OCI_ATTR_CHAR_USED` (`ub1`), size character columns as `MaxValue(char_len * 4, data_size)` clamped to `65535`, and mirror the fix in `QueryWithStringBinds`. |

### 2. Sibling Correctness & Concurrency Bugs

| Priority | Finding | Code Evidence | Fix Direction |
| :--- | :--- | :--- | :--- |
| Critical | **Silent `BLOB` / `RAW` / `LONG RAW` trailing `0x00` truncation**: `SetStringLikeValue()` calls `RawSlice()` for both `VARCHAR` and `BLOB`. `RawSlice()` strips `data[length - 1] == '\0'`, silently chopping the last byte off any `SQLT_BIN` binary payload ending in `0x00`. Existing `test_write_lobs.test:43` only tests leading `\x00` (`\x00\x01\x02`). | `src/oracle_type_conversion.cpp:15-21,234-251`, `src/oracle_scan.cpp:640-643`[^type-conv][^oracle-scan] | Pass raw `(data, length)` directly to `StringVector::AddStringOrBlob` for `LogicalTypeId::BLOB` without calling `RawSlice()`; switching text defines to `SQLT_CHR` removes the trailing-NUL hack for strings too. |
| High | **`DetectOracleVersionInternal()` skips fallback & caches failure forever**: `SELECT VERSION_FULL FROM V$INSTANCE` and `SELECT VERSION FROM PRODUCT_COMPONENT_VERSION` share one `try` block. Non-DBA accounts lacking `V$INSTANCE` privileges (including `duckdb_test`) throw `ORA-00942` directly into `catch`, skipping `PRODUCT_COMPONENT_VERSION`, leaving `supports_json_type = false`, and caching `version_detected = true` permanently. Note: `test/integration_tests/oracle/streaming.test:190-195` currently asserts `ORA-40478` on a 64000-byte JSON doc because `JSON_SERIALIZE(... RETURNING CLOB)` was silently bypassed; update that test to verify <=65535B succeeds and >65535B triggers the bounded-buffer error. | `src/storage/oracle_catalog.cpp:194-250`[^catalog-state] | Isolate `V$INSTANCE` in its own `try/catch` so `PRODUCT_COMPONENT_VERSION` actually executes on `ORA-00942`; only set `version_detected = true` when a version string parses or both catalog queries legitimately return no rows (not on transient network failures). |
| High | **`ClearCaches()` drops `ATTACH`-pinned `current_schema`**: `ApplyOptions` stores `current_schema` on `OracleCatalogState` and inserts unused `"oracle_current_schema"` into `attach_overridden_keys`, but `ClearCaches()` clears `current_schema.clear()`, reverting future lookups to `SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA')`. | `src/storage/oracle_catalog.cpp:90-92,113-119`, `src/oracle_settings.cpp:181-182`[^catalog-state] | Store `configured_current_schema` separately (immutable across `ClearCaches()`) and restore it on cache clear; drop the dead `"oracle_current_schema"` key insert in `ApplyAttachOptions`. |
| High | **Data race on `pool->stale` and POSIX `getenv`/`setenv` race**: `~OracleConnectionHandle()` reads non-atomic `bool pool->stale` outside `pool->lock` while `Clear()` mutates it under lock. Separately, 14 hot-path `getenv("ORACLE_DEBUG")` calls across scan, pushdown, functions, and write race with `ScopedTnsAdmin` calling `setenv`/`unsetenv("TNS_ADMIN")`. | `src/oracle_connection_manager.cpp:142,207`, `src/include/oracle_connection_manager.hpp:35`, `src/oracle_scan.cpp`, `src/oracle_pushdown.cpp`, `src/oracle_functions.cpp`, `src/storage/oracle_write.cpp`[^conn-mgr][^conn-mgr-hdr] | Change `pool->stale` to `std::atomic<bool>` (or check under `pool->lock`). Add a thread-safe one-time `OracleDebugEnabled()` helper (`static const bool` initialized once) in `oracle_utils.hpp` and replace all 14 `getenv("ORACLE_DEBUG")` calls. |
| High | **Pool key omits timeouts & `oracle_stmt_cache_size` is inert**: `OraclePoolKey` hashes only `{connection_string, wallet_path}` so pooled sessions keep stale `OCI_ATTR_CALL_TIMEOUT` / `OCI_ATTR_STMTCACHESIZE` after `SET` changes, and `CreateConnection:376` forces `10000ms` on `srvhp` even when `call_timeout_ms = 0`. In addition, `OCI_ATTR_STMTCACHESIZE` has zero effect because all paths use legacy `OCIHandleAlloc` + `OCIStmtPrepare` + `OCIHandleFree` instead of `OCISessionBegin(..., OCI_STMT_CACHE)` + `OCIStmtPrepare2` + `OCIStmtRelease`. | `src/include/oracle_connection_manager.hpp:39-46`, `src/oracle_connection_manager.cpp:372-383,432-444`[^conn-mgr-hdr][^conn-mgr] | Apply updated `OCI_ATTR_CALL_TIMEOUT` on checkout (or include timeout settings in pool reuse checks) and honor `call_timeout_ms == 0` as disabled after attach; either wire `OCIStmtPrepare2`/`OCIStmtRelease` with `OCI_STMT_CACHE` (`0x00000040`) or track statement caching explicitly. |
| Medium | **Unguarded non-finite timestamp write & incomplete `OracleBindData::Equals`**: `BindColumn` `SQLT_ODT` fallback casts arbitrary types to `TIMESTAMP` without checking `duck_ts.IsFinite()` (unlike lines 692, 702). `OracleBindData::Equals` compares only `{query, connection_string, wallet_path}`, omitting `settings`, `direct_from_sql`, and `pushdown_clauses`. | `src/storage/oracle_write.cpp:715-727`, `src/oracle_scan.cpp:90-94`[^oracle-write][^oracle-scan] | Add `IsFinite()` guard in the `SQLT_ODT` fallback branch and compare all semantic bind fields in `OracleBindData::Equals`. |

### 3. Performance, Code Smells, Dead Code & Cleanup

| Area | Finding | Code Evidence | Impact / Action |
| :--- | :--- | :--- | :--- |
| Performance | **Redundant `OCIPing()` on every pool checkout**: `Acquire()` calls `IsOracleContextHealthy(*ctx, true)` (`OCIPing`) on every idle checkout, adding a full network RTT before every metadata lookup, scan, or write. | `src/oracle_connection_manager.cpp:292`[^conn-mgr] | Record `last_used` timestamp on idle contexts and run `OCIPing` only after an idle threshold (for example 30s), while keeping the zero-RTT `OCI_ATTR_SERVER_STATUS` check on every checkout. |
| Performance | **Redundant `OCI_DESCRIBE_ONLY` round-trip on cached attached tables**: `OracleTableEntry::GetScanFunction()` calls `OracleBindInternal()`, which checks out a connection and runs `OCI_DESCRIBE_ONLY`, then immediately overwrites `return_types`, `original_types`, `oracle_type_names`, `pushdown_eligible`, and `oci_sizes` from `column_metadata`. | `src/storage/oracle_table_entry.cpp:283-305`[^table-entry] | Persist column size (`data_length`, `char_length`, `char_used`, `charset_form`) on `OracleColumnMetadata` during `LoadColumns()` and build `OracleBindData` directly without an extra Oracle round-trip. |
| Performance | **4000B/4096B per-column buffer floor & per-row dispatch/allocations**: `OracleInitGlobal` allocates at least `4000B * fetch_size` per column even for `NUMBER`/`DATE`/`VARCHAR2(10)` (~1 MB/col at `array_size = 256`, ~8 MB/col at `2048`), switches on `target_type.id()` per row inside the fetch loop, and heap-allocates `std::string` + `Value` per row in `ParseDecimal`. `OracleWriteGlobalState::Sink` starts string columns at `4096B` despite computing exact chunk `max_len`, and `FormatOracleVector` allocates `std::ostringstream` per row. `QueryWithStringBinds` fetches 1 row per `OCIStmtFetch2` call. | `src/oracle_scan.cpp:621-644,742-751`, `src/oracle_type_conversion.cpp:133-140`, `src/storage/oracle_write.cpp:219-227,273-284,537`, `src/oracle_connection.cpp:108`[^oracle-scan][^type-conv][^oracle-write][^oracle-conn] | Use type-aware compact floors (`64B` for `NUMBER`/`DATE`/`TIMESTAMP`/`FLOAT`, `MaxValue(char_size * 4, data_size)` for strings), hoist column type dispatch outside the row loop, parse `DECIMAL` directly into flat vectors, use `duckdb_fmt::memory_buffer` in `FormatOracleVector`, start write buffers from `max_len`, and batch-fetch metadata rows. |
| Dead Code & Smells | **Dead `TO_CHAR` check, dead `"OCI CHARACTER"`, duplicate macro, O(N^2) helper, unpruned registry**: `OracleQueryBind` checks `converted_select_exprs` for `"TO_CHAR"` (never emitted; falsely disables pushdown on column names containing `TO_CHAR`); `CanPushdownLike` checks `"OCI CHARACTER"` (never emitted); `oracle_oci_api.hpp:122-125` duplicates `constexpr ub4 OCI_ATTR_VECTOR_DATA_FORMAT` with `#define`; `HasDuplicateColumnNames` is $O(N^2)$; `OracleCatalogState::Register` never prunes expired `weak_ptr` entries. | `src/oracle_scan.cpp:417-421`, `src/oracle_pushdown.cpp:178-179`, `src/include/oracle_oci_api.hpp:122-125`, `src/include/oracle_utils.hpp:133-142`, `src/storage/oracle_catalog.cpp:121-128`[^oracle-scan][^pushdown][^oci-api-hdr][^oracle-utils][^catalog-state] | Remove dead checks and duplicate `#define`, switch `HasDuplicateColumnNames` to `unordered_set<string>`, and prune expired `weak_ptr`s on `Register()`. |
| Docs & Config Drift | **CI exclusions, `COMPATIBILITY.md`, `.gitignore`, and OKF knowledge drift**: `description.yml` excludes 8 platforms while `main-distribution-pipeline.yml` excludes 6 (missing `windows_amd64_mingw;windows_arm64`); `docs/COMPATIBILITY.md:16` lists a 4th Instant Client scan step that `src/oracle_oci_api.cpp` does not implement; `.gitignore` keeps unused `test/python/__pycache__/`, `test_connection.test`, `uv.toml`; `scripts/test_integration.sh` keeps `LEGACY_INTEGRATION_TEMP_TEST_FILE`; OKF chapters (`domains/duckdb-extension.md`, `architecture/oracle-oci-subsystem.md`, `review-duckdb-extension/references/false-positive-suppressions.md`) drift on `filter_pushdown = false`, `EnsureOCILoaded`, `OracleContext` file path, `TIME_ZONE = '+00:00'`, and `OraclePoolKey`. | `description.yml:8`, `.github/workflows/main-distribution-pipeline.yml:26`, `docs/COMPATIBILITY.md:16`, `.gitignore:7,15,27,38`, `.agents/bundles/knowledge/` | Align `exclude_archs`, update `docs/COMPATIBILITY.md` (or add the fallback directories), prune dead `.gitignore`/script entries, and sync the drifted OKF chapters. (Keep `.clang-format`/`.clang-tidy`/`.editorconfig` symlinks into `duckdb/` untouched.) |

### 4. Test Stack (`pytest-databases` Check) & Multi-Track Community Extensions Strategy

- **`pytest-databases` is not used**: `duckdb-oracle` has no `pyproject.toml`, no Python test directory, and no `pytest` or `pytest-databases` dependency. All tests run through DuckDB's native C++ SQLLogicTest runner (`./build/release/test/unittest`): 17 offline unit `.test` files (`make test-unit`) and 22 containerized integration `.test` files orchestrated by `scripts/test_integration.sh` against `gvenzl/oracle-free:23-slim` with Oracle Instant Client Basic `23.26.2.0.0` (`scripts/setup_oci_linux.sh`)[^test-harness]. Optional speedup: default `ORACLE_IMAGE` in CI/local scripts can use `gvenzl/oracle-free:23-slim-faststart` for faster startup.
- **Issue [#51](https://github.com/cofin/duckdb-oracle/issues/51) & PR [#52](https://github.com/cofin/duckdb-oracle/pull/52)**: Manual release approval via a protected `release` GitHub Environment already has open PR [#52](https://github.com/cofin/duckdb-oracle/pull/52) (`ci/release-approval`). On `main`, commit `91fca40` bumped `description.yml` to `0.3.3` for DuckDB `v2.0.1`, while the latest Git tag, `CHANGELOG.md`, and `duckdb/community-extensions` descriptor all remain at `0.3.2`.
- **Supported older DuckDB tracks in `duckdb/community-extensions`** (verified against live `duckdb/community-extensions` workflows):
  - **`ref` -> DuckDB `v2.0.1` (`build.yml`)**: **Active and deployed.** Must be updated after merging fixes and tagging the new `main` release (for example `v0.3.4`).
  - **`variegata` -> DuckDB `v1.5.6` (`build_variegata.yml`)**: **Active and deployed.** `extensions/oracle/description.yml` already tracks `variegata: 30e2c0e4588f7dbff54804666d773e2012ee2c90` (`feat/duckdb-v1.5.6`, `v0.2.4`). Backporting the encoding and correctness fixes to `feat/duckdb-v1.5.6` (`v0.2.5`) and updating `repo.variegata` delivers the fix to DuckDB `v1.5.6` users (remembering `scripts/build.py` skips rebuilding `variegata` unless `repo.variegata` changes).
  - **`andium` -> DuckDB `v1.4.5` (`build_andium.yml`)**: **Disabled upstream (`if: false`).** `build_next.yml` (`ref_next`) is also disabled (`if: false`). Do not add `andium` (`v1.4.5`) support; only `ref` (`v2.0.1`) and `variegata` (`v1.5.6`) are active community build tracks.

## Proposed Two-Spec Plan Structure

1. **Spec 1 — `encoding-reliability-and-cleanup`** (fixes + performance + cleanup on `main`, with optional backport chapter for `feat/duckdb-v1.5.6`):
   - **Job 1 (`src/include/oracle_oci_api.hpp`, `src/oracle_oci_api.cpp`, `src/include/oracle_connection_manager.hpp`, `src/oracle_connection_manager.cpp`)**: Add `OCIEnvNlsCreate` (`873`, `873`, `OCI_NCHAR_LITERAL_REPLACE_ON`), required OCI charset/attribute constants, `NLS_SORT = 'BINARY' NLS_COMP = 'BINARY'`, atomic `pool->stale`, idle-threshold `OCIPing`, timeout reuse/zero-disable fix, and duplicate macro removal.
   - **Job 2 (`src/oracle_scan.cpp`, `src/include/oracle_table_function.hpp`, `src/oracle_type_conversion.cpp`, `src/oracle_type_registry.cpp`, `src/include/oracle_type_registry.hpp`, `src/oracle_connection.cpp`, `src/storage/oracle_table_entry.cpp`, `src/include/oracle_table_entry.hpp`)**: Propagate `OCI_ATTR_CHARSET_FORM` (`SQLCS_NCHAR`), switch text defines to `SQLT_CHR` (or `+1` NUL), fix `RawSlice` trailing-`0x00` `BLOB`/`RAW` corruption, fix UTF-8 buffer sizing (`OCI_ATTR_CHAR_USED` `ub1`) + compact non-string floors, hoist per-row type dispatch, eliminate redundant `OCI_DESCRIBE_ONLY` on attached tables, fix `OracleBindData::Equals`, remove dead `TO_CHAR` check, and batch-fetch `QueryWithStringBinds`.
   - **Job 3 (`src/storage/oracle_write.cpp`, `src/oracle_pushdown.cpp`)**: Apply `SQLCS_NCHAR` on write binds for `NCHAR`/`NVARCHAR2`/`NCLOB`, guard non-finite timestamps in `SQLT_ODT` fallback, trim initial write buffer floor, replace `std::ostringstream` in `FormatOracleVector` with `duckdb_fmt`, handle `NVARCHAR2` `N'...'` / non-ASCII pushdown, and remove dead `"OCI CHARACTER"` check.
   - **Job 4 (`src/storage/oracle_catalog.cpp`, `src/include/oracle_catalog_state.hpp`, `src/oracle_settings.cpp`, `src/include/oracle_utils.hpp`, `src/oracle_functions.cpp`)**: Fix `DetectOracleVersionInternal()` `V$INSTANCE` -> `PRODUCT_COMPONENT_VERSION` fallback, preserve `ATTACH`-pinned `current_schema` across `ClearCaches()`, add cached `OracleDebugEnabled()` helper, optimize `HasDuplicateColumnNames` to $O(N)$, and prune expired `Registry()` entries.
   - **Job 5 (`test/integration_tests/oracle/type_conversion.test`, `pushdown.test`, `write.test`, `streaming.test`, `test/integration_tests/test_write_lobs.test`)**: Add Polish diacritics (`ąśćżźęółć`), 4-byte UTF-8 emoji, `VARCHAR2(N CHAR)` boundary, `NCHAR`/`NVARCHAR2`/`NCLOB` read/write/pushdown, and trailing-`0x00` `BLOB`/`RAW` regression tests, and update `streaming.test` for working `JSON_SERIALIZE`.
   - **Job 6 (CI, docs, OKF sync, and `feat/duckdb-v1.5.6` backport)**: Align `exclude_archs`, prune stale `.gitignore`/script entries, update `docs/COMPATIBILITY.md` and drifted OKF knowledge chapters, and backport core C++ encoding/correctness fixes onto `feat/duckdb-v1.5.6`.
2. **Spec 2 — `release-and-community-extensions-submission`** (separate release tracking spec):
   - Coordinate and merge PR [#52](https://github.com/cofin/duckdb-oracle/pull/52) (protected `release` environment for Issue [#51](https://github.com/cofin/duckdb-oracle/issues/51)).
   - Update `CHANGELOG.md` and `docs/COMPATIBILITY.md`, bump and release `main` (`v0.3.4` for DuckDB `v2.0.1`) and `feat/duckdb-v1.5.6` (`v0.2.5` for DuckDB `v1.5.6`), and verify tagged GitHub Releases and `gh-pages` artifacts.
   - Update the `duckdb-community-extensions` contribution branch (`extensions/oracle/description.yml`) with `version: 0.3.4`, exact 40-char `repo.ref` (`main` release SHA), and exact 40-char `repo.variegata` (`feat/duckdb-v1.5.6` release SHA), keeping `andium` omitted, and submit the PR to `duckdb/community-extensions`.

## Skipped Subtrees & Open Risks

- Skipped upstream submodules (`duckdb/`, `extension-ci-tools/`), build outputs (`build/`, `.cache/`, `duckdb_unittest_tempdir/`), and local ignored caches (`vcpkg/`, `oracle_sdk/`).
- Live Oracle verification of Polish diacritics on a non-Unicode database charset (for example `EE8ISO8859P2` or `WE8MSWIN1252` with `AL16UTF16` NCHAR) requires explicit container setup beyond the default `AL32UTF8` `gvenzl/oracle-free:23-slim` image; testing with `NLS_LANG` unset AND `NLS_LANG=POLISH_POLAND.EE8MSWIN1250` against `AL32UTF8` validates the client override directly.
- Full `OCIStmtPrepare2`/`OCIStmtRelease` statement caching requires pairing `OCISessionBegin(..., OCI_STMT_CACHE)` and replacing `OCIHandleAlloc`/`OCIHandleFree` statement lifecycles across all four statement callers (`oracle_scan.cpp`, `oracle_connection.cpp`, `oracle_functions.cpp`, `oracle_write.cpp`); confirm during planning whether to include it in Spec 1 or defer it.
- Keeping `FP-OCI-02` (`65535`-byte `ub2` define/bind cap) intentional means streaming >64 KB LOBs via `OCILobRead2`/`OCILobWrite2` remains a separate future enhancement rather than a bug fix.
